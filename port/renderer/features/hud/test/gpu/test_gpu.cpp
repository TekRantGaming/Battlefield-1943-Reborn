// The screen's comfort and the marks on the ground against NativeXRenderer's own (docs/r2d/hud.md): the frames of runs.h
// drawn by our passes on our backend and compared, texel for texel, with the files the reference wrote (reference.cpp).
//
// The pipelines are the workers' work in the game, and the test is a worker: the thread that draws makes none and waits
// for none.
//
// Usage: bf_hud_gpu_test --reference FOLDER [--times] [--pictures FOLDER] [--no-validation] [--device N]
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <map>
#include <string>

#include "../../../ground/decal.h"
#include "../../../ground/rings.h"
#include "../../../weather/shader_code.h"
#include "../../../weather/test/harness.h"
#include "../../../../backend/pool.h"
#include "../../comfort.h"

namespace bf::render::weather {
std::span<const ShaderCode> extra_shaders();  // the test's own programs (shaders.py --extra)
}

namespace g = bf::render::gfx;

#include "runs.h"

using namespace marks_test;
namespace backend = bf::render::backend;
namespace test = bf::render::weather::test;
namespace hud = bf::render::features::hud;
namespace ground = bf::render::features::ground;
using test::expect;
using test::g_failures;

namespace {

double g_clock = 0.0;
hud::Comfort::Wish g_wish;

struct OurHost : Host {
  explicit OurHost(test::Gpu& gpu) : gpu(gpu) { device = &gpu.gfx; }
  bool frame(const std::function<void(g::IDeviceContext&)>& record) override { return gpu.frame(record); }
  bool read(g::ITexture* texture, Field& out) override {
    test::Picture p;
    if (!test::read(gpu, texture, p)) return false;
    out.width = p.width, out.height = p.height, out.texels = std::move(p.texels);
    return true;
  }
  g::RefCntAutoPtr<g::IShader> shader(const char* name, g::SHADER_TYPE) override {
    return test::shader(gpu.gfx, bf::render::weather::extra_shaders(), name);
  }
  // The layer makes no multisampled texture: in the program they are the draw path's, taken over as here.
  g::RefCntAutoPtr<g::ITexture> multisampled(const g::TextureDesc& desc) override {
    g::RefCntAutoPtr<g::ITexture> out;
    const bool depth = desc.BindFlags & g::BIND_DEPTH_STENCIL;
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D, info.format = VkFormat(desc.Format), info.extent = {desc.Width, desc.Height, 1};
    info.mipLevels = info.arrayLayers = 1, info.samples = VkSampleCountFlagBits(desc.SampleCount);
    info.usage = depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                       : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    backend::Image& image = images.emplace_back();
    if (!gpu.allocator.make_image(info, backend::MemoryUse::kDevice, image)) return out;
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = image.handle, view.viewType = VK_IMAGE_VIEW_TYPE_2D, view.format = info.format;
    view.subresourceRange = {VkImageAspectFlags(depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT), 0, 1, 0, 1};
    if (gpu.device->fn.vkCreateImageView(gpu.device->handle, &view, nullptr, &views.emplace_back()) != VK_SUCCESS) return out;
    g::ImportedImage given;
    given.name = desc.Name, given.image = image.handle, given.format = info.format, given.samples = desc.SampleCount;
    given.width = desc.Width, given.height = desc.Height, given.bind = desc.BindFlags;
    given.attachment = views.back(), given.sampled = depth ? VK_NULL_HANDLE : views.back();
    gpu.gfx.Import(given, &out);
    return out;
  }
  // Once nothing uses them any more.
  ~OurHost() override {
    gpu.device->wait_idle();
    for (VkImageView view : views) gpu.device->fn.vkDestroyImageView(gpu.device->handle, view, nullptr);
    for (backend::Image& image : images) gpu.allocator.destroy(image);
  }
  std::deque<backend::Image> images;
  std::deque<VkImageView> views;
  void clock(double seconds) override { g_clock = std::llround(seconds * 1e7) / 1e7; }
  double real_ms() override {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }
  test::Gpu& gpu;
};

struct Times {
  std::vector<double> gpu, cpu;
};

// The reference's times: "comfort reduced" to the GPU's and the CPU's milliseconds.
std::map<std::string, std::pair<double, double>> times_of(const std::string& path) {
  std::map<std::string, std::pair<double, double>> out;
  std::ifstream in(path);
  std::string pass, name;
  double gpu, cpu;
  while (in >> pass >> name >> gpu >> cpu) out[pass + " " + name] = {gpu, cpu};
  return out;
}
void say_times(const std::map<std::string, std::pair<double, double>>& theirs, const std::string& name, const Times& t) {
  const auto found = theirs.find(name);
  const double gpu = undisturbed(t.gpu), cpu = undisturbed(t.cpu);
  std::printf("%-20s gpu %.4f ms (reference %.4f)   cpu %.4f ms (reference %.4f)\n", name.c_str(), gpu,
              found == theirs.end() ? 0.0 : found->second.first, cpu, found == theirs.end() ? 0.0 : found->second.second);
}

struct Total {
  uint64_t texels = 0, different = 0;
  double worst = 0.0;
};
// Every channel of every texel, to the bit.
void compare(const std::string& what, const Field& ours, const Field& theirs, Total& total) {
  if (ours.width != theirs.width || ours.height != theirs.height) {
    expect(false, what + ": another size");
    return;
  }
  uint64_t different = 0;
  size_t first = 0;
  double worst = 0.0;
  for (size_t i = 0; i < ours.texels.size(); i += 4) {
    if (!std::memcmp(&ours.texels[i], &theirs.texels[i], 16)) continue;
    if (!different++) first = i;
    for (size_t k = 0; k < 4; ++k) worst = std::max(worst, std::fabs(double(ours.texels[i + k]) - double(theirs.texels[i + k])));
  }
  total.texels += ours.texels.size() / 4, total.different += different, total.worst = std::max(total.worst, worst);
  if (different) {
    std::printf("%s: %llu of %zu texels differ, the most by %.6f\n", what.c_str(), (unsigned long long)different,
                ours.texels.size() / 4, worst);
    const float *o = &ours.texels[first], *r = &theirs.texels[first];
    std::printf("  the first at %zu, %zu: ours %g %g %g %g, the original %g %g %g %g\n", first / 4 % ours.width,
                first / 4 / ours.width, o[0], o[1], o[2], o[3], r[0], r[1], r[2], r[3]);
  }
  expect(different == 0, what);
}

using Turn = backend::Pool::Turn;
void begin_work(backend::Pool& pool) {
  pool.set_workers({[] {}, [](bool) {}});
  pool.tell(1);  // from this thread: it is the one that draws
}
void work(backend::Pool& pool) {
  while (pool.work(Turn::kFirst)) {
  }
}
uint32_t made_or_waited(const backend::Pool& pool) { return pool.stats().here + pool.stats().waited; }

// The comfort switched on in a match. (Before the other runs, which leave its pipelines behind.)
void comfort_comes_on(OurHost& host) {
  const ComfortCase& c = comfort_cases()[0];
  g::RefCntAutoPtr<g::ITexture> picture = comfort_texture(host, c, 0);
  if (Field sent; !host.read(picture, sent)) return expect(false, "comfort on: a picture");
  hud::Comfort comfort([] { return g_wish; }, [] { return g_clock; });
  g_wish = hud::Comfort::Wish();
  g_wish.level = 2;
  const auto frame = [&](uint64_t later = 0) {
    VkImageView out = VK_NULL_HANDLE;
    host.frame([&](g::IDeviceContext& x) {
      const VkCommandBuffer cmd = x.command_buffer();
      const g::ITextureView* const read = picture->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE);
      x.use(picture, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
      x.end();
      if (comfort.wanted()) {
        out = comfort.apply(*host.gpu.device, host.gpu.allocator, cmd,
                            read->handle(), read->id() + later, {c.width, c.height});
      }
      x.begin(cmd);
    });
    comfort.close(host.gpu.device->graphics.mark());
    return out != VK_NULL_HANDLE;
  };
  backend::Pool& pool = *host.gpu.device->pool;
  begin_work(pool);
  const uint32_t before = made_or_waited(pool);
  expect(!frame() && !frame(), "comfort on: the picture stays as it is until the pipelines are there");
  work(pool);
  expect(frame() && !comfort.stats().failures, "comfort on: then it is on");
  expect(made_or_waited(pool) == before, "comfort on: the thread that draws made no pipeline");
  expect(frame() && comfort.stats().sizes == 1, "comfort on: the picture's sets are kept");
  expect(frame(1u << 20) && comfort.stats().sizes == 2, "comfort on: a later picture with the same handle has its own");
  host.gpu.device->wait_idle();
  comfort.destroy();
  pool.end_workers();
}

void run_comfort(OurHost& host, const std::string& reference, bool times) {
  const auto theirs = times ? times_of(reference + "/reference_times.txt") : std::map<std::string, std::pair<double, double>>();
  double now = 1000.0;
  Total total;
  for (const ComfortCase& c : comfort_cases()) {
    hud::Comfort comfort([] { return g_wish; }, [] { return g_clock; });
    comfort.result_usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    Timer timer(host);
    Times spent;
    g::RefCntAutoPtr<g::ITexture> kept;
    const int frames = times ? 200 : c.frames;
    for (int i = 0; i < frames; ++i) {
      now += c.step(i);
      host.clock(now);
      const float* matrix = c.matrix(i);
      g_wish = hud::Comfort::Wish();
      g_wish.level = c.level(i);
      g_wish.colour = matrix != nullptr;
      if (matrix) std::copy(matrix, matrix + 9, g_wish.matrix);
      g::RefCntAutoPtr<g::ITexture> picture = times && kept ? kept : comfort_texture(host, c, i);
      // The layer sends a texture's texels with its own first work, and the comfort is none of it: a copy does it.
      if (Field sent; picture != kept) host.read(picture, sent);
      if (times) kept = picture;
      VkImageView out = VK_NULL_HANDLE;
      host.frame([&](g::IDeviceContext& x) {
        const VkCommandBuffer cmd = x.command_buffer();
        const g::ITextureView* const read = picture->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE);
        x.use(picture, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
        x.BeginQuery(timer.query);
        x.end();
        const double start = host.real_ms();
        if (comfort.wanted()) {
          out = comfort.apply(host.gpu.device.operator*(), host.gpu.allocator, cmd,
                              read->handle(), read->id(), {c.width, c.height});
        }
        spent.cpu.push_back(host.real_ms() - start);
        x.begin(cmd);
        x.EndQuery(timer.query);
      });
      if (double ms = 0.0; timer.read(ms) && i > 5) spent.gpu.push_back(ms);
      if (!times) {
        char name[96];
        std::snprintf(name, sizeof(name), "comfort_%s_%02d", c.name, i);
        Field ours, original;
        if (out) {
          g::ImportedImage image;
          image.name = name, image.image = comfort.result_image(), image.format = VK_FORMAT_R16G16B16A16_SFLOAT;
          image.width = c.width, image.height = c.height, image.sampled = out;
          g::RefCntAutoPtr<g::ITexture> texture;
          host.gpu.gfx.Import(image, &texture);
          texture->set_usage({VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT});
          expect(host.read(texture, ours), std::string(name) + " read");
        } else {
          ours.width = ours.height = 1, ours.texels = {-1.0f, 0.0f, 0.0f, 0.0f};
        }
        if (!read_field(reference + "/" + name + ".bin", original)) {
          expect(false, std::string(name) + ": no reference");
        } else {
          compare(name, ours, original, total);
        }
      }
      comfort.close(host.gpu.device->graphics.mark());
    }
    host.gpu.device->wait_idle();
    if (times) say_times(theirs, std::string("comfort ") + c.name, spent);
    comfort.destroy();
  }
  if (!times) {
    std::printf("comfort: %llu texels, %llu differ, the most by %g\n", (unsigned long long)total.texels,
                (unsigned long long)total.different, total.worst);
  }
}

void run_marks(OurHost& host, const std::string& reference, bool times, const std::string& pictures) {
  const auto theirs = times ? times_of(reference + "/reference_times.txt") : std::map<std::string, std::pair<double, double>>();
  std::map<std::string, ground::Daylight> lights;
  std::ifstream in(reference + "/marks_light.txt");
  for (std::string name; in >> name;) {
    std::string words[8];
    for (std::string& w : words) in >> w;
    const auto number = [&](int i) { return float(std::strtod(words[i].c_str(), nullptr)); };
    ground::Daylight& at = lights[name];
    for (int i = 0; i < 3; ++i) at.key[i] = number(i), at.sky[i] = number(3 + i);
    at.sun_elevation = number(6), at.sun_turn = number(7);
  }
  SceneTargets targets;
  const Drawing d = drawing();
  bf::render::api::GroundDecalSet set;
  set.vertices = d.vertices, set.rgba = d.rgba, set.width = d.width, set.height = d.height;
  for (int i = 0; i < 2; ++i) set.right[i] = d.right[i], set.up[i] = d.up[i];
  set.fade_from = d.fade_from, set.fade_to = d.fade_to;
  bf::render::api::GroundRing rings[4];
  for (int i = 0; i < 4; ++i) {
    std::copy(kRings[i].centre, kRings[i].centre + 3, rings[i].centre);
    std::copy(kRings[i].colour, kRings[i].colour + 4, rings[i].colour);
    rings[i].radius = kRings[i].radius, rings[i].width = kRings[i].width, rings[i].turn = kRings[i].turn;
  }
  auto shadow = shadow_texture(host);
  float rows[3][3][4];
  shadow_rows(rows);
  ground::Decal decal;
  decal.set(set);
  ground::Rings ring_pass;
  backend::Pool& pool = *host.gpu.device->pool;
  begin_work(pool);
  Total total;
  for (const MarksCase& c : marks_cases()) {
    if (!targets.make(host, c.width, c.height, c.samples)) return expect(false, "the scene's targets");
    if (!lights.count(c.name)) {
      expect(false, std::string(c.name) + ": no light of the reference");
      continue;
    }
    const View v = view_of(c);
    ground::Terrain t;
    std::memcpy(t.scale, kScale, sizeof(kScale)), std::memcpy(t.offset, kOffset, sizeof(kOffset));
    std::memcpy(t.uv, kUv, sizeof(kUv));
    t.depth_compare = VK_COMPARE_OP_GREATER_OR_EQUAL;
    t.height_size = kHeightSize;
    t.part_count = 2;
    for (int p = 0; p < 2; ++p) {
      auto& part = t.parts[p];
      std::memcpy(part.wvp, v.wvp[p], sizeof(part.wvp));
      part.viewport = g::Viewport(0.0f, 0.0f, float(c.width), float(c.height), v.depth[p][0], v.depth[p][1]);
      part.scissor = {p ? v.far_from : 0, 0, int32_t(c.width), int32_t(c.height)};
      for (int i = 0; i < 3; ++i) part.ndc_scale[i] = 1.0f;
      part.ndc_offset[0] = 1.0f / float(c.width), part.ndc_offset[1] = -1.0f / float(c.height);
    }
    g::RefCntAutoPtr<g::ITexture> heights;
    ground::Scene scene;
    scene.terrain = &t;
    if (c.heightmap >= 0) {
      heights = height_texture(host, c.heightmap);
      scene.height = heights->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE);
    }
    scene.height_decode = float(std::max(c.heightmap, 0));
    scene.light = lights[c.name];
    scene.noon_azimuth = 195.0f;
    if (c.shadow) scene.shadow = shadow->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE), scene.cascades = rows;
    scene.color = targets.drawn_color();
    const ground::Into into{scene.color->GetDesc().Format, targets.drawn_depth()->GetDesc().Format, c.samples, t.depth_compare};
    pool.rehearse("marks", [&] { ground::Decal::rehearse(host.gpu.gfx, into), ground::Rings::rehearse(host.gpu.gfx, into); });
    work(pool);
    const uint32_t before = made_or_waited(pool);
    Timer timers[2] = {Timer(host), Timer(host)};
    Times spent[2];
    const char* const names[2] = {"decal", "rings"};
    const int frames = times ? 200 : 1;
    for (int i = 0; i < frames; ++i) {
      for (int mark = 0; mark < 2; ++mark) {
        host.frame([&](g::IDeviceContext& x) {
          targets.draw(x, scene_constants(c, v));
          x.BeginQuery(timers[mark].query);
          const double start = host.real_ms();
          scene.depth = mark == 0 ? targets.drawn_depth() : targets.depth.RawPtr();
          if (mark == 0) decal.draw(host.gpu.gfx, x, scene);
          else ring_pass.draw(host.gpu.gfx, x, scene, rings);
          spent[mark].cpu.push_back(host.real_ms() - start);
          x.EndQuery(timers[mark].query);
          if (targets.multisampled() && !times) targets.split(x);
        });
        if (double ms = 0.0; timers[mark].read(ms) && i > 5) spent[mark].gpu.push_back(ms);
        if (times) continue;
        const std::string name = std::string(names[mark]) + "_" + c.name;
        Field ours, original;
        expect(host.read(targets.seen(), ours), name + " read");
        if (!read_field(reference + "/" + name + ".bin", original)) {
          expect(false, name + ": no reference");
          continue;
        }
        compare(name, ours, original, total);
        if (!pictures.empty()) {
          const auto save = [&](const char* side, const Field& field) {
            test::Picture p;
            p.width = field.width, p.height = field.height, p.texels = field.texels;
            test::write_ppm(pictures + "/" + name + side + ".ppm", p);
          };
          save("_ours", ours), save("_original", original);
        }
      }
    }
    expect(made_or_waited(pool) == before, std::string(c.name) + ": the thread that draws made no pipeline");
    if (times) say_times(theirs, std::string("decal ") + c.name, spent[0]), say_times(theirs, std::string("rings ") + c.name, spent[1]);
  }
  if (!times) {
    std::printf("marks: %llu texels, %llu differ, the most by %g\n", (unsigned long long)total.texels,
                (unsigned long long)total.different, total.worst);
  }
  host.gpu.device->wait_idle();
  decal.release();
  ring_pass.release();
  pool.end_workers();
}

}  // namespace

int main(int argc, char** argv) {
  const test::Options options = test::options(argc, argv);
  std::string reference, pictures;
  bool times = false;
  for (size_t i = 0; i < options.rest.size(); ++i) {
    if (options.rest[i] == "--reference" && i + 1 < options.rest.size()) reference = options.rest[++i];
    else if (options.rest[i] == "--pictures" && i + 1 < options.rest.size()) pictures = options.rest[++i];
    else if (options.rest[i] == "--times") times = true;
  }
  if (reference.empty()) return 2;
  test::Gpu gpu;
  if (!gpu.create(options)) return 1;
  {
    OurHost host(gpu);
    comfort_comes_on(host);
    run_comfort(host, reference, times);
    run_marks(host, reference, times, pictures);
  }
  return gpu.finish();
}
