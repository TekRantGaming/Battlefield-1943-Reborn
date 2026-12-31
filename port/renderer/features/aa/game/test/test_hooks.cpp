#if defined(_WIN32) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS  // fopen
#endif
// The test of the hooks a feature draws with (task T-0221), on the GPU, without the game: the session's public calls
// for a feature (port/renderer/draw/src/session.h) and the glue's list of game features (frame.h). Two features are
// built in, as in the program: the post antialiasing of T-0211 (aa_game.cpp) and a test
// listener of this file. They are attached the way the glue attaches them (each feature of the list, in the order of
// the names, with the frame, the kept draws and the session). Then frames are driven through the features' frame as
// the glue drives it: a draw that starts the main view, the AO resolve, the scene copy (a real clear and resolve on
// the session into a texture of the output's size), the composite, a HUD draw, the frame's end and Present.
//
// Checks:
// - the list holds both features, "aa" before "test", and each attach ran once;
// - the test listener is told every point, as many times as the frame counts them; so is the antialiasing (its scene
//   copies in its report);
// - at each resolve point frame_commands gives a command buffer with no render pass open;
// - the antialiasing finds the scene copy's texture through resolved() and applies FXAA once a frame;
// - its picture equals FXAA applied straight on the same picture through the session's public calls (the same
//   Antialiasing class), differs from the picture with none, only where the picture has an edge, and keeps alpha. In
//   every second frame the frame is told before the Resolve and after it, as the program does it: then the Resolve
//   writes the antialiasing's own picture (HostSession::resolve_into), and the result is the same;
// - every submit is told to the submit listener with a rising point, the last equal to last_submit, and the queue
//   passes it;
// - no error from the validation layer or the driver, no submit failed.
//
//   test_hooks [--frames N] [--device N]
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../../../../draw/src/session.h"
#include "../../../game/frame.h"
#include "../../../game/kept_draws.h"
#include "../../aa.h"

using namespace bf::render;
using namespace bf::render::draw;
namespace features = bf::render::features;
namespace aa = bf::render::features::aa;

namespace {

int g_failures = 0;
uint64_t g_checks = 0;

bool check(bool ok, uint32_t frame, const char* what) {
  ++g_checks;
  if (!ok && g_failures++ < 30) std::printf("FAIL frame %u: %s\n", frame, what);
  return ok;
}

constexpr uint32_t kWidth = 1280, kHeight = 720;  // Battlefield 1943's output (frame_points.h)
constexpr uint32_t kSceneCaller = 0x82586834u, kAoCaller = 0x825868A4u;
constexpr uint32_t kScene = 0x1E000000u;   // the scene copy's destination
constexpr uint32_t kDirect = 0x1E400000u;  // the same picture, antialiased straight
constexpr uint32_t kPlain = 0x1E800000u;   // the same picture, not antialiased

// The test listener: counts every point, checks the command buffer at the resolve points, counts the submits.
class TestListener final : public features::Listener, public HostSession::SubmitListener {
 public:
  explicit TestListener(HostSession* session) : session_(session) {}
  struct Counts {
    uint64_t scene_copies = 0, upscale_points = 0, ao_points = 0, view_starts = 0, composites = 0, draws = 0;
    uint64_t presents = 0, commands = 0, bad_commands = 0, submits = 0, not_rising = 0;
  } c;
  uint64_t last_point = 0;

  void scene_copy(const features::ResolveOutcome&) override {
    ++c.scene_copies;
    at_resolve();
  }
  void upscale_point(const features::ResolveOutcome&) override {
    ++c.upscale_points;
    at_resolve();
  }
  void ao_point(const features::ResolveOutcome&) override {
    ++c.ao_points;
    at_resolve();
  }
  void view_start(const features::DrawInfo&, const features::DrawPoints&) override { ++c.view_starts; }
  void composite(const features::DrawInfo&, const features::DrawPoints&) override { ++c.composites; }
  void draw(const features::DrawInfo&, const features::DrawPoints&) override { ++c.draws; }
  void present() override { ++c.presents; }
  void submitted(uint64_t point) override {
    ++c.submits;
    if (point <= last_point) ++c.not_rising;
    last_point = point;
  }

 private:
  void at_resolve() {
    const VkCommandBuffer cmd = session_->frame_commands();
    ++c.commands;
    if (cmd == VK_NULL_HANDLE || session_->draws().pass_open() || !session_->commands_open()) ++c.bad_commands;
  }
  HostSession* session_;
};

TestListener* g_test = nullptr;
uint32_t g_test_attached = 0;

void test_attach(const features::FeatureHost& host) {
  ++g_test_attached;
  if (g_test || !host.frame || !host.session) return;
  g_test = new TestListener(host.session);
  host.frame->add(g_test);
  host.session->add_submit_listener(g_test);
}

features::GameFeature g_test_feature{"test", &test_attach, nullptr};
const bool g_test_added = features::add_game_feature(g_test_feature);

// A picture with edges into color target 0 (a surface of the output's size): black, with white steps along a
// diagonal (rectangles 40 pixels high, each 24 pixels further right) and a white square in the middle, 4 pixels further
// right with each frame, so that no frame has the picture of another.
void draw_picture(HostSession& session, uint32_t frame, GuestSurface (&surfaces)[5]) {
  for (GuestSurface& surface : surfaces) surface = GuestSurface();
  surfaces[0] = read_surface(0x3000, false, kWidth, 0, (kWidth - 1) << 18 | (kHeight - 1) << 3);
  ClearPlan black;
  black.color[3] = 1.0f;
  ClearOp whole;
  whole.target = 0;
  whole.color = true;
  whole.rect = {0, 0, int32_t(kWidth), int32_t(kHeight)};
  black.ops.push_back(whole);
  check(session.clear(black, surfaces).cleared == 1, frame, "the picture's background is cleared");
  ClearPlan white;
  for (float& v : white.color) v = 1.0f;
  for (int32_t step = 0; step < 18; ++step) {
    ClearOp op = whole;
    op.rect = {0, step * 40, 100 + step * 24, step * 40 + 40};
    white.ops.push_back(op);
  }
  ClearOp square = whole;
  square.rect = {600 + int32_t(frame % 100) * 4, 300, 700 + int32_t(frame % 100) * 4, 400};
  white.ops.push_back(square);
  check(session.clear(white, surfaces).cleared == white.ops.size(), frame, "the picture's steps are cleared");
}

// The resolve of color target 0 into a k_8_8_8_8 2D texture of the output's size at `address`.
void fetch_of(uint32_t address, uint32_t (&fetch)[6]) {
  for (uint32_t& word : fetch) word = 0;
  fetch[1] = address | 6u;
  fetch[2] = (kWidth - 1) | (kHeight - 1) << 13;
  fetch[5] = 1u << 9;
}

void resolve_picture(HostSession& session, uint32_t address, uint32_t frame, const GuestSurface (&surfaces)[5]) {
  HostResolveCall resolve;
  resolve.has_texture = true;
  fetch_of(address, resolve.fetch);
  resolve.dest_info = 6u << 7;
  const ResolvePlan plan;  // no fault, a converting copy from color target 0
  check(session.resolve(plan, resolve, surfaces).copies == 1, frame, "the resolve copies once");
}

// The 256 vec4 of a vertex shader's float constants with a perspective in registers 0 to 3.
struct Constants {
  float registers[256 * 4] = {};
  uint64_t bitmap[4] = {0xF, 0, 0, 0};
  Constants() {
    const float rows[16] = {1.5f, 0, 0, 0, 0, 2.0f, 0, 0, 0, 0, 1.0001f, -0.1f, 0, 0, 1.0f, 0};
    std::memcpy(registers, rows, sizeof(rows));
  }
};

// FXAA straight on the newest texture at `address`, through the session's public calls, as aa_game.cpp does.
bool apply_direct(HostSession& session, aa::Antialiasing& straight, uint32_t address) {
  ResolvedTexture* texture = session.resolved().find_newest(address);
  if (!texture || !texture->made || texture->cube || !texture->slice0) return false;
  const VkCommandBuffer cmd = session.frame_commands();
  if (cmd == VK_NULL_HANDLE) return false;
  aa::Image image;
  image.image = texture->image.handle;
  image.view = texture->slice0;
  image.format = texture->format;
  image.width = texture->width;
  image.height = texture->height;
  image.layout = texture->use.layout;
  image.stages = texture->use.stages;
  image.access = texture->use.access;
  if (!straight.apply(cmd, image)) return false;
  texture->use.layout = image.layout;
  texture->use.stages = image.stages;
  texture->use.access = image.access;
  return true;
}

// Whether a pixel has a neighbour within 2 pixels of another value in the plain picture.
bool near_edge(const HostSession::Picture& plain, uint32_t x, uint32_t y) {
  const uint8_t* at = &plain.texels[(size_t(y) * plain.width + x) * 4];
  for (int32_t dy = -2; dy <= 2; ++dy) {
    for (int32_t dx = -2; dx <= 2; ++dx) {
      const int32_t nx = int32_t(x) + dx, ny = int32_t(y) + dy;
      if (nx < 0 || ny < 0 || nx >= int32_t(plain.width) || ny >= int32_t(plain.height)) continue;
      if (std::memcmp(at, &plain.texels[(size_t(ny) * plain.width + nx) * 4], 4) != 0) return true;
    }
  }
  return false;
}

// The listener's picture of a frame against the same picture antialiased straight and not at all.
void compare(uint32_t frame, const HostSession::Picture& scene, const HostSession::Picture& straight,
             const HostSession::Picture& plain) {
  const bool sized = scene.width == kWidth && scene.height == kHeight && scene.bytes_per_texel == 4 &&
                     straight.width == kWidth && plain.width == kWidth && plain.height == kHeight &&
                     scene.texels.size() == plain.texels.size() && straight.texels.size() == plain.texels.size();
  if (!check(sized, frame, "the pictures have the output's size")) return;
  check(scene.texels == straight.texels, frame, "the listener's picture is FXAA applied straight");
  uint64_t changed = 0, away = 0, alpha = 0;
  for (uint32_t y = 0; y < kHeight; ++y) {
    for (uint32_t x = 0; x < kWidth; ++x) {
      const size_t i = (size_t(y) * kWidth + x) * 4;
      if (std::memcmp(&scene.texels[i], &plain.texels[i], 4) == 0) continue;
      ++changed;
      if (!near_edge(plain, x, y)) ++away;
      if (scene.texels[i + 3] != plain.texels[i + 3]) ++alpha;
    }
  }
  std::printf("frame %u: %llu pixels changed by FXAA, %llu away from an edge, %llu alpha changed\n", frame,
              (unsigned long long)changed, (unsigned long long)away, (unsigned long long)alpha);
  check(changed > 0, frame, "FXAA changed the picture");
  check(away == 0, frame, "FXAA changed only pixels at an edge");
  check(alpha == 0, frame, "FXAA kept alpha");
}

}  // namespace

int main(int argc, char** argv) {
  uint32_t frames = 4;
  int32_t index = -1;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--frames") && i + 1 < argc) frames = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--device") && i + 1 < argc) index = std::atoi(argv[++i]);
  }
  if (!frames) return 2;
  // The antialiasing reads its method at its first scene copy, as in the game.
#if defined(_WIN32)
  _putenv_s("BF_FEATURES_AA", "fxaa");
#else
  setenv("BF_FEATURES_AA", "fxaa", 1);
#endif
  std::string error;
  std::vector<uint8_t> memory(size_t(64) << 20);
  SessionConfig config;
  config.device_index = index;
  config.validation = true;  // when the PC has the layer; its absence is no error
  config.draws_per_submit = 3;
  HostSession session;
  if (!session.create(config, {memory.data(), memory.size()}, &error)) {
    std::printf("FAIL session: %s\n", error.c_str());
    return 2;
  }
  std::printf("device: %s\n", session.device_name());

  // The list, then the attach as the glue does it (features/api/session_features.cpp).
  check(g_test_added, 0, "the test feature is added to the list");
  std::vector<std::string> names;
  for (const features::GameFeature* f = features::game_features(); f; f = f->next) names.push_back(f->name);
  check(names.size() == 2 && names[0] == "aa" && names[1] == "test", 0, "the list is aa, then test");
  check(!features::add_game_feature(g_test_feature), 0, "a feature is not added twice");
  features::Frame frame;
  features::KeptDraws kept;
  features::FeatureHost host;
  host.frame = &frame;
  host.kept = &kept;
  host.session = &session;
  for (features::GameFeature* f = features::game_features(); f; f = f->next) {
    if (f->attach) f->attach(host);
  }
  check(g_test_attached == 1 && g_test != nullptr, 0, "the test feature is attached once");
  if (!g_test) return 1;

  const Constants constants;
  uint32_t scene_fetch[6], ao_fetch[6];
  fetch_of(kScene, scene_fetch);
  fetch_of(0x1EC00000u, ao_fetch);
  HostSession::Picture scene, plain, direct_picture;
  uint32_t compared = 0;
  aa::Antialiasing straight;
  aa::Setting fxaa = aa::parse_setting("fxaa");
  check(straight.create(session.device(), session.allocator(), fxaa, &error), 0, "the direct FXAA is made");
  for (uint32_t f = 0; f < frames; ++f) {
    // A depth writing draw of the output's size with a perspective: the main view starts (and the sky's class).
    features::DrawInfo view;
    view.pixel_shader = true;
    view.pixel_hash = features::kSkyDomePixel;
    view.sized_width = view.color0_width = kWidth;
    view.sized_height = view.color0_height = kHeight;
    view.color_count = 1;
    view.depth_enable = view.depth_write = true;
    view.vertex_registers = constants.registers;
    for (int i = 0; i < 4; ++i) view.vertex_float_bitmap[i] = constants.bitmap[i];
    const features::DrawPoints started = frame.draw(view);
    check(started.view_start, f, "the view starts");

    // The AO resolve from a depth surface of the output's size.
    features::ResolveCall ao;
    ao.caller = kAoCaller;
    ao.surface_bound = ao.surface_depth = true;
    ao.surface_width = kWidth;
    ao.surface_height = kHeight;
    ao.has_texture = true;
    std::memcpy(ao.fetch, ao_fetch, sizeof(ao_fetch));
    check(frame.resolve(ao, nullptr, 0).ao_main, f, "the AO point in the view");

    // The scene copy: the picture resolved on the session, and the frame told (the upscale point too), before and after
    // as the program does it, or in one after it.
    GuestSurface surfaces[5];
    draw_picture(session, f, surfaces);
    features::ResolveCall copy;
    copy.caller = kSceneCaller;
    copy.surface_bound = true;
    copy.surface_width = kWidth;
    copy.surface_height = kHeight;
    copy.has_texture = true;
    std::memcpy(copy.fetch, scene_fetch, sizeof(scene_fetch));
    features::ResolveOutcome out;
    if (f & 1) {
      out = frame.resolve_before(copy);
      resolve_picture(session, kScene, f, surfaces);
      frame.resolve_after(out, copy, nullptr, 0);
    } else {
      resolve_picture(session, kScene, f, surfaces);
      out = frame.resolve(copy, nullptr, 0);
    }
    check(out.points.scene_copy && out.points.upscale_point, f, "the scene copy and the upscale point");

    // The composite, then a HUD draw.
    features::DrawInfo flat;
    flat.sized_width = flat.color0_width = kWidth;
    flat.sized_height = flat.color0_height = kHeight;
    flat.color_count = 1;
    check(frame.draw(flat).composite, f, "the composite");
    check(frame.draw(flat).hud, f, "a HUD draw");

    if (f + 2 >= frames) {
      // The last two frames: the antialiased picture read back, and the same picture antialiased straight and not at all.
      check(session.read_resolved(kScene, scene), f, "the scene copy read back");
      draw_picture(session, f, surfaces);
      resolve_picture(session, kDirect, f, surfaces);
      check(apply_direct(session, straight, kDirect), f, "FXAA straight");
      check(session.read_resolved(kDirect, direct_picture), f, "the straight picture read back");
      draw_picture(session, f, surfaces);
      resolve_picture(session, kPlain, f, surfaces);
      check(session.read_resolved(kPlain, plain), f, "the plain picture read back");
      compare(f, scene, direct_picture, plain);
      ++compared;
    }
    // The frame's end submits what is open (nothing, when the last read back submitted it all).
    const uint64_t point = session.end_frame();
    const uint64_t last = session.last_submit();
    check(last != 0 && (point == 0 || point == last) && last == g_test->last_point, f,
          "the frame's submit is told to the submit listener");
    check(session.device().graphics.wait(last, 5000000000ull), f, "the queue passes the told point");
    frame.present();
    straight.frame_end();
  }

  // Every point told, as often as the frame counts it.
  const auto& fc = frame.counts();
  const TestListener::Counts& c = g_test->c;
  check(c.scene_copies == frames && fc.scene_copies == frames, frames, "a scene copy each frame");
  check(c.upscale_points == fc.upscale_points && c.upscale_points == frames, frames, "the upscale points");
  check(c.ao_points == fc.ao_main && c.ao_points == frames, frames, "the AO points");
  check(c.view_starts == fc.view_starts && c.view_starts == frames, frames, "the view starts");
  check(c.composites == fc.composites && c.composites == frames, frames, "the composites");
  check(c.draws == 2 * uint64_t(frames), frames, "the classed draws (the sky and the HUD)");
  check(c.presents == frames && frame.frames() == frames, frames, "the presents");
  check(c.commands == 3 * uint64_t(frames) && c.bad_commands == 0, frames,
        "a command buffer with no pass open at every resolve point");
  check(c.submits >= frames && c.not_rising == 0, frames, "the submits rise");

  // The antialiasing's own account, from its report.
  char report[4096] = {};
  if (FILE* file = std::tmpfile()) {
    for (const features::GameFeature* f = features::game_features(); f; f = f->next) {
      if (f->report) f->report(file);
    }
    std::rewind(file);
    const size_t n = std::fread(report, 1, sizeof(report) - 1, file);
    report[n] = 0;
    std::fclose(file);
  }
  check(report[0] != 0, frames, "the features' report is written");
  std::printf("%s", report);
  char want[64];
  std::snprintf(want, sizeof(want), "feature aa\tscene copies\t%u\n", frames);
  check(std::strstr(report, want) != nullptr, frames, "the antialiasing is told every scene copy");
  std::snprintf(want, sizeof(want), "feature aa\tapplied\t%u\n", frames);
  check(std::strstr(report, want) != nullptr, frames, "the antialiasing applies FXAA each frame");
  std::snprintf(want, sizeof(want), "feature aa\twithout a copy of the picture\t%u\n", frames / 2);
  check(std::strstr(report, want) != nullptr, frames, "in every frame told as the program does it without a copy");
  check(std::strstr(report, "feature aa\tno texture\t0\n") != nullptr, frames, "the antialiasing finds its texture");
  check(std::strstr(report, "feature aa\tmethod\tfxaa\n") != nullptr, frames, "the method is FXAA");

  check(compared == (frames < 2 ? frames : 2), frames, "the pictures were compared");
  session.device().wait_idle();
  straight.destroy();
  check(session.device().instance->errors.load() == 0, frames, "no error from the layer or the driver");
  check(session.stats().failed_submits == 0, frames, "no submit failed");
  session.remove_submit_listener(g_test);
  session.destroy();
  std::printf("%llu checks, %d failed\n", (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
