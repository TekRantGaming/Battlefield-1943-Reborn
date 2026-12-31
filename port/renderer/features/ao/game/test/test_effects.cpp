// The opaque effects on the GPU with real draws and no window (track api of docs/recomp-into-decomp.md).
//
// A session as the program makes it (port/renderer/draw/src/session.h), with the prepared set of two vertex shaders and
// a pixel shader of the draw path's own test (port/renderer/draw/test/shaders/draw_test.*). One of the vertex shaders has
// the hash of Battlefield 1943's undergrowth. A scene of the output's size is drawn with the game's depth (0.1 / distance):
// the ground, a far wall, boxes, and tufts of undergrowth among them. The effects hear the draws as the glue tells them,
// and run at the AO point.
//
// Checks, at render scales 1, 1.5 and 2, on pictures read back:
//   - the keep out mask (D432): where a tuft is the nearest thing the colour is what it was, bit for bit; everywhere
//     else it is what the occlusion without the mask makes of it, bit for bit; and without the mask the occlusion does
//     change the tufts;
//   - host MSAA: every draw drawn again with one sample is where the first samples show it (game/first_sample.h);
//   - the temporal pass left out in a frame without a camera vote (gtao.h) changes no bit of the picture, for the
//     occlusion and for each level of the global light, against the pass run as NativeXRenderer runs it;
//   - with a vote the passes run and keep a history;
//   - host MSAA: the occlusion alone goes into the colour's twin, and away from edges the resolved picture is the one of
//     a scene without MSAA within a few levels; with the global light on both go through the one sample image.
//
// --bench: the times of each preset at the scales of 720p, 1080p, 1440p and 4K, on the GPU (timestamps) and on the CPU
// (the recording), with the temporal pass left out and run.
//
// --reference FOLDER: the scene's depth and colour as files, for NativeXRenderer's own classes (reference/reference.cpp),
// and our picture of each case of reference/runs.h. With --bench our times of the presets there, on the same scene. The
// size is 3200 x 1800, or --scale times 1280 x 720.
//
//   test_effects --set <scratch file> --vs <spv> --ps <spv> [--seed N] [--bench] [--frames N] [--device N]
//                [--reference FOLDER [--scale F]]
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "../../../../device/src/state.h"
#include "../../../../draw/src/session.h"
#include "../../../../shaders/modification.h"
#include "../../../../draw/src/blit.h"
#include "../../../api/test/set_config.h"
#include "../../../game/first_sample.h"
#include "../../src/opaque_effects.h"
#include "reference/runs.h"

using namespace bf::render;
using namespace bf::render::draw;
namespace features = bf::render::features;
namespace ao = bf::render::features::ao;

namespace {

int g_failures = 0;
uint64_t g_checks = 0;

bool expect(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok && ++g_failures <= 40) std::printf("FAIL %s\n", what.c_str());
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
  float real(float lo, float hi) { return lo + (hi - lo) * float(next() >> 40) / float(1 << 24); }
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

constexpr uint32_t kMemoryBytes = 32u << 20;
constexpr uint32_t kWidth = 1280, kHeight = 720;
constexpr uint32_t kTexture = 0x00100000, kArena = 0x00200000;
constexpr uint64_t kTuftHash = ao::KeepOut::kVertexShader, kWorldHash = 0x7E57000000000031ull;
constexpr uint64_t kPixelHash = 0x7E57000000000032ull;
constexpr uint32_t kVertexFloat = 20, kPixelFloat = 5, kTextureFetch = 1, kTriangleStrip = 6;
constexpr uint32_t kProgramControl = 1u | (1u << 8);
constexpr float kPx = 1.2f, kPy = 2.1333f;  // the projection's scales

// A quad: its corners in view space (x right, y up, z forward), its colour, and whether it is undergrowth.
struct Quad {
  float corner[4][3];
  float color[4];
  bool tuft = false;
};

std::vector<Quad> make_scene(uint64_t seed) {
  Rng r(seed);
  std::vector<Quad> scene;
  auto add = [&](std::initializer_list<float> xyz, bool tuft) {
    Quad q;
    int i = 0;
    for (float v : xyz) q.corner[i / 3][i % 3] = v, ++i;
    for (float& c : q.color) c = r.real(0.25f, 0.95f);
    q.color[3] = 1.0f;
    q.tuft = tuft;
    scene.push_back(q);
  };
  const float ground = -1.6f;
  add({-300, ground, 400, 300, ground, 400, -3, ground, 0.8f, 3, ground, 0.8f}, false);
  add({-200, 30, 180, 200, 30, 180, -200, ground, 180, 200, ground, 180}, false);
  for (int i = 0; i < 40; ++i) {  // boxes: a front, a side and a top
    const float z = r.real(4.0f, 90.0f), x = r.real(-0.7f, 0.7f) * z, w = r.real(0.5f, 4.0f), d = r.real(0.5f, 4.0f);
    const float top = ground + r.real(0.4f, 5.0f), side = x > 0 ? x : x + w;
    add({x, top, z, x + w, top, z, x, ground, z, x + w, ground, z}, false);
    add({side, top, z, side, top, z + d, side, ground, z, side, ground, z + d}, false);
    add({x, top, z + d, x + w, top, z + d, x, top, z, x + w, top, z}, false);
  }
  for (int i = 0; i < 32; ++i) {
    const float z = r.real(1.5f, 25.0f), x = r.real(-0.7f, 0.7f) * z, w = r.real(0.3f, 1.2f);
    const float top = ground + r.real(0.2f, 0.7f), lean = r.real(-0.2f, 0.2f);
    add({x, top, z + lean, x + w, top, z + lean, x, ground, z, x + w, ground, z}, true);
  }
  return scene;
}

struct Picture {
  uint32_t width = 0, height = 0;
  std::vector<uint8_t> texels;  // four bytes a pixel
  bool operator==(const Picture& o) const { return width == o.width && height == o.height && texels == o.texels; }
};

class Test {
 public:
  bool create(const char* set_path, const std::vector<uint8_t>& vs, const std::vector<uint8_t>& ps, float scale,
              int32_t msaa, int32_t index, std::string* error, ColorFormat format = ColorFormat::k8888);
  void destroy() {
    session.device().wait_idle();
    blitter_.destroy();
    effects.destroy();
    session.destroy();
  }
  // Draws the scene and tells the effects; with `run` the effects at the AO point. `ids`: each quad's own number as its
  // colour, for the map of what is nearest.
  void frame(const std::vector<Quad>& scene, bool run, bool ids = false);
  Picture read() { return read(surfaces_[0], VK_IMAGE_ASPECT_COLOR_BIT, 4); }
  // Host MSAA, in the frame that was just drawn. What each pixel's first sample shows; and every draw drawn again with
  // one sample over the depth that came down from those samples: moved to them (features/game/first_sample.h), or as
  // NativeXRenderer draws it, at the pixels' middles, at its own depth or a hair nearer.
  std::pair<Picture, Picture> first_sample(bool moved);
  // The colour or the depth target as it is, `bytes` a pixel.
  Picture read(const GuestSurface& surface, VkImageAspectFlags aspect, uint32_t bytes);
  const GuestSurface& color() const { return surfaces_[0]; }
  const GuestSurface& depth() const { return surfaces_[4]; }

  HostSession session;
  ao::OpaqueEffects effects;
  ao::OpaqueEffects::FrameInputs inputs;
  double cpu_us = 0.0, cpu_min_us = 1e9;  // the recording of the effects
  uint64_t cpu_frames = 0;

 private:
  std::vector<uint8_t> memory_ = std::vector<uint8_t>(kMemoryBytes);
  bf::device::State state_;
  GuestSurface surfaces_[5];
  DrawPart part_;
  uint64_t frame_ = 0;
  const std::vector<Quad>* written_ = nullptr;
  std::vector<RecordedDraw> drawn_;  // this frame's, each as it was drawn
  GuestSurface firsts_, again_;      // two pictures more
  Blitter blitter_;
};

bf_shaders::ShaderAnalysis vertex_analysis() {
  bf_shaders::ShaderAnalysis a;
  a.float_bitmap[0] = uint64_t(1) << kVertexFloat;
  a.float_count = 1;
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

bool Test::create(const char* set_path, const std::vector<uint8_t>& vs, const std::vector<uint8_t>& ps, float scale,
                  int32_t msaa, int32_t index, std::string* error, ColorFormat format) {
  const uint32_t size = (kWidth - 1) << 18 | (kHeight - 1) << 3;
  const uint32_t color_info = uint32_t(format) << 16;
  surfaces_[0] = read_surface(0x3000, false, kWidth, color_info, size);
  surfaces_[4] = read_surface(0x3100, true, kWidth, 720 | 1u << 16, size);  // the game's float depth
  firsts_ = read_surface(0x3200, false, kWidth, color_info | 0x400, size);
  again_ = read_surface(0x3300, false, kWidth, color_info | 0x500, size);
  bf::device::State& s = state_;
  s.reset();
  s.programs.mode.value = 4;
  s.targets.surface_info.value = kWidth;
  s.targets.info.value[0] = color_info;
  s.targets.info.value[1] = 720 | 1u << 16;
  s.targets.color_mask.value = 0xF;
  s.blend.target0.value = 0x00010001;
  s.depth.control.value = (1u << 1) | (1u << 2) | (6u << 4);  // test and write, nearer or equal: the larger value
  s.raster.clip_control.value = 1u << 19;
  s.raster.transform_control.value = 0x3F;
  s.raster.vertex_control.value = 1;
  const float transform[6] = {kWidth / 2.0f, kWidth / 2.0f, -(kHeight / 2.0f), kHeight / 2.0f, 1.0f, 0.0f};
  for (uint32_t i = 0; i < 6; ++i) s.view.transform.value[i] = float_bits(transform[i]);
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
  config.device_index = index;
  config.validation = true;  // when the PC has the layer; its absence is no error
  config.nan_clip = false;   // the test's own shaders are not made for it
  config.scale = scale;
  config.msaa = msaa;
  {
    bf_shaders::PreparedSet set;
    if (!features::config_for_device(config, set, error)) return false;
    bf_shaders::DrawInputs in;
    in.regs.sq_program_cntl = kProgramControl;
    in.regs.pa_cl_clip_cntl = s.raster.clip_control.value;
    in.regs.vgt_draw_initiator = part_.draw.initiator;
    in.regs.rb_modecontrol = s.programs.mode.value;
    in.regs.rb_surface_info = s.targets.surface_info.value;
    in.regs.rb_color_info[0] = color_info;
    in.regs.rb_colorcontrol = s.blend.color_control.value;
    in.regs.rb_color_mask = s.targets.color_mask.value;
    const bf_shaders::ShaderAnalysis va = vertex_analysis(), pa = pixel_analysis();
    const bf_shaders::DrawModifications m = bf_shaders::ChooseModifications(va, &pa, in);
    for (uint64_t hash : {kTuftHash, kWorldHash}) {
      set.AddAnalysis({0, hash}, va);
      set.Add({0, hash, m.vertex}, vs);
    }
    set.AddAnalysis({1, kPixelHash}, pa);
    set.Add({1, kPixelHash, m.pixel}, ps);
    if (!set.Write(set_path, error)) return false;
  }
  if (!session.create(config, {memory_.data(), memory_.size()}, error)) return false;
  uint32_t* t = &s.sent.fetch[6 * kTextureFetch];
  t[0] = 2u | (1u << 22);
  t[1] = 6u | (2u << 6) | (kTexture & ~0xFFFu);
  t[2] = 1u | (1u << 13);
  t[3] = 0x688u << 1;
  t[5] = 1u << 9;
  session.announce(kTexture, 0x2000, bf::resources::Source::kTextureUnlock);
  if (!blitter_.create(session.device(), session.device().graphics, error)) return false;
  return effects.create(session.device(), &session.draws(), error);
}

void Test::frame(const std::vector<Quad>& scene, bool run, bool ids) {
  bf::device::State& s = state_;
  if (written_ != &scene) {
    for (size_t i = 0; i < scene.size(); ++i) {
      for (uint32_t v = 0; v < 4; ++v) {
        const float* c = scene[i].corner[v];
        const float p[4] = {kPx * c[0], kPy * c[1], 0.1f, c[2]};  // z / w = 0.1 / distance
        for (uint32_t k = 0; k < 4; ++k) {
          const uint32_t bits = float_bits(p[k]), at = uint32_t(kArena + i * 64 + v * 16 + k * 4);
          memory_[at] = uint8_t(bits >> 24), memory_[at + 1] = uint8_t(bits >> 16);
          memory_[at + 2] = uint8_t(bits >> 8), memory_[at + 3] = uint8_t(bits);
        }
      }
    }
    session.announce(kArena, uint32_t(scene.size() * 64), bf::resources::Source::kFlushCpuRange);
    written_ = &scene;
  }
  ClearPlan clear;
  clear.color[0] = 0.5f, clear.color[1] = 0.6f, clear.color[2] = 0.8f, clear.color[3] = 1.0f;
  if (ids) clear.color[0] = clear.color[1] = clear.color[2] = 0.0f;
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

  uint32_t* constants = s.sent.constants.data();
  const float rows[16] = {kPx, 0, 0, 0, 0, kPy, 0, 0, 0, 0, 1.0f, -0.1f, 0, 0, 1.0f, 0};
  for (int i = 0; i < 16; ++i) constants[i] = float_bits(rows[i]);
  for (int i = 0; i < 4; ++i) constants[(256 + kPixelFloat) * 4 + i] = 0;  // the texture counts for nothing
  bool view = false;
  drawn_.clear();
  for (size_t i = 0; i < scene.size(); ++i) {
    const Quad& q = scene[i];
    s.sent.fetch[0] = uint32_t(kArena + i * 64) | 3u;
    s.sent.fetch[1] = 2u | ((64 / 4) << 2);
    for (int k = 0; k < 4; ++k) {
      const float id[4] = {float(i + 1) / 255.0f, q.tuft ? 1.0f : 0.0f, 0.0f, 1.0f};
      constants[kVertexFloat * 4 + k] = float_bits(ids ? id[k] : q.color[k]);
    }
    DrawCall call;
    call.state = &s;
    call.part = part_;
    call.program_control = kProgramControl;
    call.vertex_hash = q.tuft ? kTuftHash : kWorldHash;
    call.pixel_hash = kPixelHash;
    call.pixel_loaded = true;
    call.surfaces[0] = surfaces_[0];
    call.surfaces[4] = surfaces_[4];
    call.frame = frame_ + 1;
    const DrawResult result = session.draw(call);
    expect(result == DrawResult::kDrawn, std::string("a draw: ") + draw_result_name(result));
    if (ids && !run) {
      drawn_.emplace_back();
      expect(session.draws().recorded(drawn_.back()), "a draw's record");
    }
    if (call.vertex_hash == ao::KeepOut::kVertexShader) {
      effects.undergrowth(call, session.draws().last().fixed.state.depth_test, features::kClassOutputSized);
    }
    // As the glue tells it (features/game/frame.h).
    features::DrawInfo info;
    info.pixel_shader = true;
    info.sized_width = info.color0_width = kWidth;
    info.sized_height = info.color0_height = kHeight;
    info.color_count = 1;
    info.depth_enable = info.depth_write = true;
    info.z_min = 1.0f;
    info.z_max = 0.0f;
    info.vertex_registers = reinterpret_cast<const float*>(constants);
    info.vertex_float_bitmap[0] = 0xF;
    info.surfaces = surfaces_;
    features::DrawPoints points;
    points.view_start = !view;
    effects.draw(info, points, view, surfaces_[0], surfaces_[4]);
    view = true;
  }
  if (run) {
    expect(effects.resolve_is_point(true, true), "the AO point");
    const VkCommandBuffer cmd = session.frame_commands();
    const auto start = std::chrono::steady_clock::now();
    effects.run(cmd, session.targets(), inputs);
    const double us =
        std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
    cpu_us += us;
    cpu_min_us = std::min(cpu_min_us, us);
    ++cpu_frames;
    session.flush();
  }
  ++frame_;
}

std::pair<Picture, Picture> Test::first_sample(bool moved) {
  Targets& targets = session.targets();
  Target *color = targets.get(surfaces_[0]), *depth = targets.get(surfaces_[4]);
  Target *firsts = targets.get(firsts_), *again = targets.get(again_);
  if (!expect(color && depth && firsts && again && color->msaa && depth->msaa, "the targets and their twins")) return {};
  ClearPlan clear;
  clear.color[3] = 1.0f;
  ClearOp op;
  op.target = 0;
  op.color = true;
  op.rect = {0, 0, int32_t(kWidth), int32_t(kHeight)};
  clear.ops.push_back(op);
  const GuestSurface pictures[5] = {again_};
  session.clear(clear, pictures);
  session.target_read(depth);
  const VkCommandBuffer cmd = session.frame_commands();
  targets.use(cmd, *color, color->msaa, TargetUse::kSampled);
  targets.use(cmd, *firsts, TargetUse::kAttachment);
  targets.use(cmd, *again, TargetUse::kAttachment);
  targets.use(cmd, *depth, TargetUse::kAttachment);
  BlitOptions first;
  first.samples = color->msaa_samples, first.sample = 0;
  const BlitRect all{0, 0, color->width, color->height};
  expect(blitter_.copy(cmd, BlitSource::kColorMsaa, color->msaa.sampled, VK_NULL_HANDLE, all,
                       {firsts->attachment, firsts->format, firsts->width, firsts->height}, all, first),
         "the first samples' picture");
  for (const RecordedDraw& d : drawn_) {
    DrawOver over;
    VkViewport viewport;
    over.own_pixel = true;
    over.color = again->attachment, over.color_format = again->format;
    over.depth = depth->attachment, over.depth_format = depth->format;
    over.width = depth->width, over.height = depth->height;
    over.keep_open = true;
    features::over_first_sample(over, d.state, d.viewport, depth->msaa_samples, viewport);
    if (!moved) over.viewport = nullptr;
    const DrawResult result = session.draws().replay(cmd, d, over);
    expect(result == DrawResult::kDrawn, std::string("a draw again: ") + draw_result_name(result));
  }
  session.draws().end_pass(cmd);
  std::pair<Picture, Picture> out;
  out.first = read(firsts_, VK_IMAGE_ASPECT_COLOR_BIT, 4);
  out.second = read(again_, VK_IMAGE_ASPECT_COLOR_BIT, 4);
  return out;
}

Picture Test::read(const GuestSurface& surface, VkImageAspectFlags aspect, uint32_t texel) {
  Picture out;
  Target* target = session.targets().get(surface);
  if (!expect(target != nullptr, "the target")) return out;
  session.target_read(target);
  backend::Buffer back;
  out.width = target->width;
  out.height = target->height;
  const VkDeviceSize bytes = VkDeviceSize(out.width) * out.height * texel;
  if (!expect(session.allocator().make_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, backend::MemoryUse::kReadback,
                                              back),
              "the read back")) {
    return out;
  }
  const VkCommandBuffer cmd = session.frame_commands();
  session.targets().use(cmd, *target, TargetUse::kTransferSource);
  VkBufferImageCopy region{};
  region.imageSubresource = {aspect, 0, 0, 1};
  region.imageExtent = {out.width, out.height, 1};
  session.device().fn.vkCmdCopyImageToBuffer(cmd, target->image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                             back.handle, 1, &region);
  const uint64_t point = session.flush();
  expect(point && session.device().graphics.wait(point), "the read back's submit");
  session.allocator().invalidate(back.memory);
  out.texels.assign(back.data(), back.data() + bytes);
  session.allocator().destroy(back);
  return out;
}

ao::GtaoSettings occlusion(const char* text) {
  ao::GtaoSettings s;
  s.parse(text);
  return s;
}
ao::SsgiSettings light(const char* text) {
  ao::SsgiSettings s;
  s.parse(text);
  return s;
}

uint64_t different(const Picture& a, const Picture& b) {
  uint64_t n = 0;
  for (size_t i = 0; i + 3 < a.texels.size() && i + 3 < b.texels.size(); i += 4) {
    n += std::memcmp(&a.texels[i], &b.texels[i], 4) != 0;
  }
  return n;
}

// One scale with one MSAA setting. `flat` gets the picture with the occlusion for the comparison of the MSAA ones.
int run_checks(const char* set_path, const std::vector<uint8_t>& vs, const std::vector<uint8_t>& ps, uint64_t seed,
               float scale, int32_t msaa, int32_t index, std::map<std::string, Picture>& flat) {
  Test test;
  std::string error;
  char at[64];
  std::snprintf(at, sizeof(at), " (scale %.1f, %d samples)", double(scale), msaa);
  if (!test.create(set_path, vs, ps, scale, msaa, index, &error)) {
    std::printf("FAIL the session%s: %s\n", at, error.c_str());
    ++g_failures;
    return 1;
  }
  const std::vector<Quad> scene = make_scene(seed);
  auto shoot = [&](const char* settings, bool always = false) {
    test.effects.configure(occlusion(settings), light(settings));
    test.inputs.always_filter = always;
    test.frame(scene, true);
    const Picture p = test.read();
    test.session.end_frame();
    test.effects.present();
    return p;
  };
  test.effects.configure(occlusion("native_ao_mode=0"), light("native_gi_mode=0"));
  test.frame(scene, false, true);
  const Picture ids = test.read();
  Picture first = ids;  // what each pixel's first sample shows
  if (msaa > 1) {
    const auto moved = test.first_sample(true), still = test.first_sample(false);
    first = moved.first;
    // (A corner moved by a quarter of a pixel can come to lie the next 256th of a pixel on: where a sample is as near as
    // that to an edge, the two sides of the edge may change.)
    const uint32_t w = first.width, h = first.height;
    uint64_t wrong = 0, inside = 0;
    for (size_t i = 0; i < size_t(w) * h && moved.second.texels.size() == first.texels.size(); ++i) {
      const uint8_t* const here = &first.texels[i * 4];
      if (!std::memcmp(here, &moved.second.texels[i * 4], 4)) continue;
      ++wrong;
      const uint32_t x = uint32_t(i % w), y = uint32_t(i / w);
      bool edge = false;
      for (uint32_t v = y ? y - 1 : 0; v <= std::min(y + 1, h - 1); ++v) {
        for (uint32_t u = x ? x - 1 : 0; u <= std::min(x + 1, w - 1); ++u) {
          edge |= std::memcmp(&first.texels[(size_t(v) * w + u) * 4], here, 4) != 0;
        }
      }
      inside += !edge;
    }
    std::printf("again%s: of %llu pixels %llu do not show what their first sample shows when every draw is drawn again "
                "with one sample; at the pixels' middles, as NativeXRenderer draws them, %llu\n",
                at, (unsigned long long)w * h, (unsigned long long)wrong,
                (unsigned long long)different(still.first, still.second));
    expect(first == still.first && w && h, "the first samples' picture twice" + std::string(at));
    expect(!inside && wrong * 1000 < uint64_t(w) * h,
           "every draw drawn again is where the first samples show it" + std::string(at));
  }
  test.session.end_frame();
  test.effects.present();
  const Picture plain = shoot("native_ao_mode=0,native_gi_mode=0");
  const char* kAo = "native_ao_mode=1,native_ao_samples=3,native_gi_mode=0";
  const Picture kept = shoot(kAo);
  const auto counts = test.effects.keep_out().counts();
  expect(counts.kept == 32 && counts.drawn == 32 && counts.masks == 1 && counts.waiting == 0,
         "32 tufts kept and drawn into the mask" + std::string(at));
  const Picture bare = shoot("native_ao_mode=1,native_ao_samples=3,native_gi_mode=0,native_ao_keep_out=0");
  expect(test.effects.keep_out().counts().kept == 32, "none kept with native_ao_keep_out off" + std::string(at));

  // The mask, by what is nearest at each pixel, with MSAA at its first sample: every sample of a pixel gets the same.
  const uint32_t w = plain.width, h = plain.height;
  auto tuft = [&](uint32_t x, uint32_t y) { return first.texels[(size_t(y) * w + x) * 4 + 1] == 255; };
  uint64_t tufts = 0, tufts_changed = 0, tufts_bare = 0, others = 0, others_wrong = 0, darker = 0, brighter = 0;
  for (uint32_t y = 1; y + 1 < h; ++y) {
    for (uint32_t x = 1; x + 1 < w; ++x) {
      const size_t i = (size_t(y) * w + x) * 4;
      if (tuft(x, y)) {
        ++tufts;
        tufts_changed += std::memcmp(&kept.texels[i], &plain.texels[i], 4) != 0;
        tufts_bare += std::memcmp(&bare.texels[i], &plain.texels[i], 4) != 0;
      } else {
        ++others;
        others_wrong += std::memcmp(&kept.texels[i], &bare.texels[i], 4) != 0;
        int sum = 0;
        for (int c = 0; c < 3; ++c) sum += int(bare.texels[i + c]) - int(plain.texels[i + c]);
        darker += sum < 0;
        brighter += sum > 0;
      }
    }
  }
  std::printf("mask%s: %llu tuft pixels, %llu changed with the mask, %llu without it; %llu others, %llu not as without "
              "the mask, %llu darker by the occlusion, %llu brighter\n",
              at, (unsigned long long)tufts, (unsigned long long)tufts_changed, (unsigned long long)tufts_bare,
              (unsigned long long)others, (unsigned long long)others_wrong, (unsigned long long)darker,
              (unsigned long long)brighter);
  expect(tufts > 2000 && tufts_changed * 1000 <= (msaa > 1 ? tufts : 0),
         "no tuft's pixel is changed with the mask" + std::string(at));
  expect(tufts_bare * 10 > tufts, "the occlusion changes tufts without the mask" + std::string(at));
  expect(others_wrong * 1000 <= (msaa > 1 ? tufts : 0),
         "every other pixel is as without the mask" + std::string(at));
  expect(darker * 10 > others && brighter == 0, "the occlusion darkens, and only that" + std::string(at));

  // The temporal passes left out and run without a vote.
  const char* kinds[] = {kAo, "native_ao_mode=1,native_ao_samples=1,native_ao_quality=half,native_gi_mode=0",
                         "native_ao_mode=0,native_gi_mode=1,native_gi_quality=1",
                         "native_ao_mode=1,native_ao_samples=2,native_gi_mode=1,native_gi_quality=2",
                         "native_ao_mode=1,native_ao_samples=3,native_gi_mode=1,native_gi_quality=3"};
  for (const char* kind : kinds) {
    const bool has_ao = occlusion(kind).mode > 0, has_gi = light(kind).mode > 0;  // `last` is of the last run of each
    const Picture without = shoot(kind);
    const bool ran = (has_ao && test.effects.gtao().last().filtered) || (has_gi && test.effects.ssgi().last().filtered);
    const Picture with = shoot(kind, true);
    const bool ran_then =
        (!has_ao || test.effects.gtao().last().filtered) && (!has_gi || test.effects.ssgi().last().filtered);
    expect(!ran && ran_then, "the temporal pass is left out, and run when asked" + std::string(at));
    const uint64_t n = different(without, with);
    // The occlusion of a frame that offers the temporal pass comes out of NativeXRenderer's programs, that of the others
    // out of ours: a pixel now and then is a level off (test_programs.cpp). Without the occlusion nothing may differ.
    // A sample on the border of two places can fall to the other one: a few pixels in a million are further off.
    int most = 0;
    uint64_t far_off = 0;
    for (size_t i = 0; i < std::min(without.texels.size(), with.texels.size()); ++i) {
      const int off = std::abs(int(without.texels[i]) - int(with.texels[i]));
      most = std::max(most, off);
      far_off += off > 2;
    }
    expect((has_ao ? n * 500 < uint64_t(w) * h && far_off * 20000 < uint64_t(w) * h && most <= 16 : n == 0) && !without.texels.empty(),
           std::to_string(n) + " pixels change with the temporal pass, by " + std::to_string(most) + " levels at most, " +
               std::to_string(far_off) + " numbers by more than 2" +
               at + ": " + kind);
    expect(different(without, plain) * 20 > uint64_t(w) * h, std::string("the effects do something") + at + ": " + kind);
    if (msaa == 1) {
      flat[kind] = without;
    } else if (flat.count(kind)) {
      // Away from edges the picture is the one without MSAA: the depth is the first sample's, not the centre's, so the
      // occlusion is a little different on slopes.
      const Picture& one = flat[kind];
      uint64_t compared = 0, off = 0;
      for (uint32_t y = 2; y + 2 < h; ++y) {
        for (uint32_t x = 2; x + 2 < w; ++x) {
          const size_t i = (size_t(y) * w + x) * 4;
          bool alone = true;
          for (int dy = -2; dy <= 2 && alone; ++dy) {
            for (int dx = -2; dx <= 2; ++dx) {
              alone = alone && !std::memcmp(&ids.texels[i], &ids.texels[(size_t(y + dy) * w + x + dx) * 4], 4);
            }
          }
          if (!alone) continue;
          ++compared;
          for (int c = 0; c < 3; ++c) {
            if (std::abs(int(one.texels[i + c]) - int(without.texels[i + c])) > 6) {
              ++off;
              break;
            }
          }
        }
      }
      std::printf("msaa%s: %llu pixels away from edges, %llu more than 6 levels from the picture without MSAA: %s\n", at,
                  (unsigned long long)compared, (unsigned long long)off, kind);
      expect(compared > 1000 && off * 100 < compared * 3, "MSAA keeps the picture away from edges" + std::string(at));
    }
  }
  const auto& c = test.effects.counts();
  expect(c.ao_refused == 0 && c.gi_refused == 0 && c.no_projection == 0 && c.no_targets == 0,
         "no refusal" + std::string(at));
  expect((c.twins > 0) == (msaa > 1), "the occlusion alone goes into the colour's twin only with MSAA" + std::string(at));

  // With a vote (the camera at rest) both keep and use their history.
  features::Mat4d same{};
  for (int i = 0; i < 4; ++i) same[i * 5] = 1.0;
  test.inputs.reprojection = &same;
  test.inputs.votes = test.inputs.offers = 100;
  const uint64_t ao_before = test.effects.gtao().history_frames(), gi_before = test.effects.ssgi().history_frames();
  for (int i = 0; i < 4; ++i) shoot("native_ao_mode=1,native_gi_mode=1,native_gi_quality=2");
  expect(test.effects.gtao().history_frames() == ao_before + 3 && test.effects.ssgi().history_frames() == gi_before + 3,
         "with a vote three of four frames use the history" + std::string(at));
  test.inputs = ao::OpaqueEffects::FrameInputs();
  // The first picture again, after everything else.
  expect(shoot(kAo) == kept, "the first picture again" + std::string(at));
  expect(test.session.stats().failed_submits == 0 && !test.session.lost(), "no submit failed" + std::string(at));
  test.destroy();
  return 0;
}

// Every pass's shortest time over the frames, each frame waited for.
class PassTimes final : public ao::Work::Timer {
 public:
  bool create(backend::Device& device) {
    device_ = &device;
    VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = kStamps;
    return device.fn.vkCreateQueryPool(device.handle, &info, nullptr, &pool_) == VK_SUCCESS;
  }
  void destroy() {
    if (pool_) device_->fn.vkDestroyQueryPool(device_->handle, pool_, nullptr);
    pool_ = VK_NULL_HANDLE;
  }
  void start(VkCommandBuffer cmd) {
    device_->fn.vkCmdResetQueryPool(cmd, pool_, 0, kStamps);
    device_->fn.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool_, 0);
    names_.clear();
  }
  void passed(VkCommandBuffer cmd, const std::string& name) override {
    if (names_.size() + 1 >= kStamps) return;
    names_.push_back(name);
    device_->fn.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool_, uint32_t(names_.size()));
  }
  void read() {  // the frame's commands are done
    uint64_t at[kStamps] = {};
    const uint32_t count = uint32_t(names_.size()) + 1;
    if (device_->fn.vkGetQueryPoolResults(device_->handle, pool_, 0, count, sizeof(at), at, 8,
                                          VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT) != VK_SUCCESS) {
      return;
    }
    if (best_.size() != names_.size()) best_.assign(names_.size(), {"", 1e9});
    for (size_t i = 0; i < names_.size(); ++i) {
      const double ms = double(at[i + 1] - at[i]) * device_->properties.limits.timestampPeriod * 1e-6;
      best_[i].first = names_[i];
      best_[i].second = std::min(best_[i].second, ms);
    }
  }
  void print(const char* size, const char* preset) {
    double sum = 0.0;
    for (const auto& [name, ms] : best_) sum += ms;
    std::printf("%s %s, each pass (gpu ms, %.3f in all):\n", size, preset, sum);
    for (const auto& [name, ms] : best_) std::printf("  %-34s %.4f\n", name.c_str(), ms);
    best_.clear();
  }

 private:
  static constexpr uint32_t kStamps = 64;
  backend::Device* device_ = nullptr;
  VkQueryPool pool_ = VK_NULL_HANDLE;
  std::vector<std::string> names_;
  std::vector<std::pair<std::string, double>> best_;
};

// `only`: this scale alone, and of the preset `each` (0 medium, 1 high, 2 ultra) alone each pass, as the game runs it (no vote of the camera, so no
// passes over the last frames).
int bench(const char* set_path, const std::vector<uint8_t>& vs, const std::vector<uint8_t>& ps, uint64_t seed,
          uint32_t frames, int32_t index, float only, size_t each) {
  struct Preset {
    const char* name;
    const char* settings;
  };
  const Preset presets[] = {
      {"medium", "native_ao_mode=1,native_ao_samples=1,native_ao_quality=half,native_gi_mode=1,native_gi_quality=1"},
      {"high", "native_ao_mode=1,native_ao_samples=2,native_gi_mode=1,native_gi_quality=2"},
      {"ultra", "native_ao_mode=1,native_ao_samples=3,native_ao_quality=full,native_gi_mode=1,native_gi_quality=3"},
  };
  const std::vector<Quad> scene = make_scene(seed);
  std::vector<std::pair<float, const char*>> sizes = {
      {1.0f, "720p"}, {1.5f, "1080p"}, {2.0f, "1440p"}, {3.0f, "2160p"}};
  if (only > 0.0f) sizes = {{only, "asked"}};
  for (const auto& [scale, name] : sizes) {
    Test test;
    std::string error;
    if (!test.create(set_path, vs, ps, scale, 1, index, &error)) {
      std::printf("FAIL the session at scale %.1f: %s\n", double(scale), error.c_str());
      return 1;
    }
    test.effects.set_gpu_time(true);
    for (const Preset& p : presets) {
      if (only > 0.0f) break;
      for (const bool always : {true, false}) {
        test.effects.configure(occlusion(p.settings), light(p.settings));
        test.inputs.always_filter = always;
        for (uint32_t f = 0; f < frames + 8; ++f) {
          if (f == 8) {  // the first ones make images and pipelines
            test.effects.reset_gpu_time();
            test.cpu_us = 0.0;
            test.cpu_min_us = 1e9;
            test.cpu_frames = 0;
          }
          test.frame(scene, true);
          const uint64_t point = test.session.end_frame();
          test.effects.present();
          if (f % 3 == 2 && point) test.session.device().graphics.wait(point);  // a few frames in flight at most
        }
        const auto& t = test.effects.gpu_time();
        std::printf("%-6s %-7s %-17s gpu ms: ao %.3f (mean %.3f) gi %.3f (mean %.3f); cpu us: %.0f (mean %.0f)\n", name,
                    p.name, always ? "temporal passes" : "without them", t.ao_min_ms, t.ao_ms / double(t.frames),
                    t.gi_min_ms, t.gi_ms / double(t.frames), test.cpu_min_us,
                    test.cpu_us / double(test.cpu_frames));
      }
    }
    // Each pass by itself, in Reborn's default setting.
    PassTimes passes;
    if (passes.create(test.session.device())) {
      test.effects.set_gpu_time(false);
      test.effects.configure(occlusion(presets[each].settings), light(presets[each].settings));
      test.inputs.always_filter = only <= 0.0f;
      test.effects.work().set_timer(&passes);
      for (uint32_t f = 0; f < frames; ++f) {
        passes.start(test.session.frame_commands());
        test.frame(scene, true);
        const uint64_t point = test.session.end_frame();
        test.effects.present();
        if (point) test.session.device().graphics.wait(point);
        if (f >= 8) passes.read();
      }
      test.effects.work().set_timer(nullptr);
      passes.print(name, presets[each].name);
      test.session.device().wait_idle();
      passes.destroy();
    }
    test.destroy();
  }
  return 0;
}

// Our side of the comparison with NativeXRenderer's own classes. The undergrowth's mask is left out: they have none, and
// run_checks looks at it.
int compare(const char* set_path, const std::vector<uint8_t>& vs, const std::vector<uint8_t>& ps, uint64_t seed,
            int32_t index, const std::string& folder, float scale, bool times) {
  Test test;
  std::string error;
  if (!test.create(set_path, vs, ps, scale, 1, index, &error, ColorFormat::k2101010FloatAs16161616)) {
    std::printf("FAIL the session: %s\n", error.c_str());
    return 1;
  }
  const std::vector<Quad> scene = make_scene(seed);
  auto next = [&] {
    const uint64_t point = test.session.end_frame();
    test.effects.present();
    if (point) test.session.device().graphics.wait(point);
  };
  auto write = [&](const std::string& name, const Picture& p) {
    std::ofstream out(folder + "/" + name, std::ios::binary);
    out.write(reinterpret_cast<const char*>(p.texels.data()), std::streamsize(p.texels.size()));
    return bool(out);
  };
  test.effects.configure(occlusion("native_ao_mode=0"), light("native_gi_mode=0"));
  test.frame(scene, false);
  const Picture color = test.read(test.color(), VK_IMAGE_ASPECT_COLOR_BIT, 8);
  const Picture depth = test.read(test.depth(), VK_IMAGE_ASPECT_DEPTH_BIT, 4);
  next();
  if (!expect(write("color.bin", color) && write("depth.bin", depth), "the scene's files")) return 1;
  std::FILE* list = std::fopen((folder + "/scene.txt").c_str(), "w");
  if (!expect(list != nullptr, "scene.txt")) return 1;
  std::fprintf(list, "%u %u %.9g %.9g %.9g %.9g %.9g %.9g %.9g\n", color.width, color.height, double(scale), double(kPx),
               double(kPy), 1.0, -0.1f, 1.0, 0.0);  // the rows and the depth range of Test::frame
  std::fclose(list);
  list = std::fopen((folder + "/cases.txt").c_str(), "w");
  features::Mat4d same{};
  for (int i = 0; i < 4; ++i) same[i * 5] = 1.0;
  test.effects.set_gpu_time(times);
  int at = 0;
  for (const ao_reference::Case& c : ao_reference::kCases) {
    if (times && at++ >= ao_reference::kTimed) break;
    const std::string text = std::string(c.settings) + ",native_ao_keep_out=0";
    test.effects.configure(occlusion(text.c_str()), light(text.c_str()));
    test.inputs = ao::OpaqueEffects::FrameInputs();
    if (c.vote) {
      test.inputs.reprojection = &same;
      test.inputs.votes = test.inputs.offers = 100;
    }
    int32_t first = 0;
    const uint32_t frames = times ? ao_reference::kTimedFrames : c.frames;
    for (uint32_t f = 0; f < frames; ++f) {
      if (f == 8) test.effects.reset_gpu_time();
      test.frame(scene, true);
      // The noise of the first frame is its number: from there on the reference counts alike.
      if (!f) first = occlusion(c.settings).mode ? test.effects.gtao().last().constants.g.noise_index
                                                 : test.effects.ssgi().last().constants.noise_index;
      if (!times && f + 1 == frames) {
        const Picture ours = test.read(test.color(), VK_IMAGE_ASPECT_COLOR_BIT, 8);
        expect(write(std::string("ours_") + c.name + ".bin", ours), "our picture");
      }
      next();
    }
    std::fprintf(list, "%s %d %.9g\n", c.name, first,
                 occlusion(c.settings).mode ? double(test.effects.gtao().last().constants.g.effect_radius) : 0.0);
    const auto& t = test.effects.gpu_time();
    if (times) std::printf("time %s %.4f %.4f\n", c.name, t.ao_min_ms, t.gi_min_ms);
  }
  std::fclose(list);
  test.destroy();
  return g_failures ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
  uint64_t seed = 1;
  uint32_t frames = 100;
  int32_t index = -1;
  float scale = 0.0f;  // not asked for
  size_t each = 1;     // --bench: the preset whose passes are timed one by one
  bool times = false;
  const char *set_path = nullptr, *vs_path = nullptr, *ps_path = nullptr, *folder = nullptr;
  for (int i = 1; i < argc; ++i) {
    const char* next = i + 1 < argc ? argv[i + 1] : nullptr;
    if (!std::strcmp(argv[i], "--bench")) times = true;
    else if (!next) break;
    else if (!std::strcmp(argv[i], "--each")) each = size_t(std::clamp(std::atoi(argv[++i]), 0, 2));
    else if (!std::strcmp(argv[i], "--set")) set_path = argv[++i];
    else if (!std::strcmp(argv[i], "--vs")) vs_path = argv[++i];
    else if (!std::strcmp(argv[i], "--ps")) ps_path = argv[++i];
    else if (!std::strcmp(argv[i], "--seed")) seed = std::strtoull(argv[++i], nullptr, 10);
    else if (!std::strcmp(argv[i], "--frames")) frames = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--device")) index = std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--reference")) folder = argv[++i];
    else if (!std::strcmp(argv[i], "--scale")) scale = std::max(1.0f, float(std::atof(argv[++i])));
  }
  if (!set_path || !vs_path || !ps_path) {
    std::printf("test_effects: --set, --vs and --ps are needed\n");
    return 2;
  }
  const std::vector<uint8_t> vs = read_file(vs_path), ps = read_file(ps_path);
  if (folder) return compare(set_path, vs, ps, seed, index, folder, scale > 0.0f ? scale : 2.5f, times);
  if (times) return bench(set_path, vs, ps, seed, frames, index, scale, each);
  for (const float scale : {1.0f, 1.5f, 2.0f}) {
    std::map<std::string, Picture> flat;
    for (const int32_t msaa : {1, 4, 2}) run_checks(set_path, vs, ps, seed, scale, msaa, index, flat);
  }
  std::printf("effects: seed %llu, %llu checks, %d failures\n", (unsigned long long)seed, (unsigned long long)g_checks,
              g_failures);
  return g_failures ? 1 : 0;
}
