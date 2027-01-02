// The test of the sky, the clouds, the fog, the lens and the weather's other passes (features/sky, features/weather,
// docs/r2d/sky.md): the frames of sky_run.h drawn
// by our sky on our Vulkan layer, compared with the pictures NativeXRenderer's own sky.cpp drew of the same frames
// (reference.cpp), and with --times the time of each pass on the GPU against its time there.
//
// Usage: bf_weather_sky_test --reference FOLDER [--case NAME[,NAME..]] [--size W H] [--times] [--variants] [--pictures FOLDER]
//            [--log] [--no-validation] [--device N] [--recipes FILE]
//            --recipes: adds a line for each pipeline the run asked for, as ../recipes.py reads them
//        bf_weather_sky_test --parts [--case NAME] [--size W H]   what each draw, dispatch and copy takes of the card, by its
//            size; --times: each pass as it runs, and the passes, draws, dispatches and barriers of a frame
//        bf_weather_sky_test --by-turns [--case NAME]   the same for the clouds' savings: the old way, the map alone and all of
//            them, a dozen frames each by turns in one run, as on Low (half the clouds' texels a frame) and as on Medium
//        bf_weather_sky_test --half [--pictures FOLDER]   the lying snow in half of the pixels beside the whole; with
//            --by-turns what the two take
//        bf_weather_sky_test --pipelines N [--first]   what the pipelines the program makes ahead take on N threads, and
//            take again with the driver's results; --first: the driver has never seen the programs, as at a first start
//        bf_weather_sky_test --stop           only the light after a stop of the program, and a level that loads
//        bf_weather_sky_test --snow-comes [--first]   only what a match needs later than its first picture: no frame waits
//        bf_weather_sky_test --reach [--case NAME]  the clouds with the map of where they can be against those without it
//        bf_weather_sky_test --lean [--case NAME]   the fog's leaner programs against the original's: the same picture, and
//            only a dry world's haze has no wet look (case "dries": when the ground is dry again after a rain)
//        bf_weather_sky_test --kinds [--case NAME]  the falling weather with a program for each kind of it against the one
//            program of the original, in the scenes with a world
//        bf_weather_sky_test --air            the storm's air with the leaner programs against the original's: the same numbers
//            when a cell's particles are taken in one order, and no further apart than two runs of the original without that
//        bf_weather_sky_test --points         single bright points on the lying snow, in sixty pictures a small step apart: how
//            many the original's text leaves and how many ours does
//        with the times, the parts or the fields: --without-map, --original-fog (the variants as the original's), --damp (a
//            ground that is just too wet for a dry world's haze), --by-kind (the falling weather by kind, as in the game)
//        bf_weather_sky_test --refuse N [--case NAME]   N programs with a driver that refuses calls, as when its memory is full
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <random>
#include <sstream>
#include <thread>
#include <tuple>

#include "../../night/night.h"
#include "../../sky/cloud_mass.h"
#include "../../sky/fluid.h"
#include "../../sky/sky.h"
#include "../../sky/strikes.h"
#include "../../sky/sun_rays.h"
#include "../common.h"
#include "../game/arran_hours.h"
#include "../game/effect_light.h"
#include "../game/sea_gleam.h"
#include "../game/wet_copy_set.h"
#include "../game/world.h"
#include "../ground_fog.h"
#include "../particles.h"
#include "../pipelines.h"
#include "../wet_bake.h"
#include "../../api/feature_switch.h"
#include "../white_grass.h"
#include "harness.h"
#include "refusing.h"

namespace bf::render::weather {
std::span<const ShaderCode> extra_shaders();  // the test's own programs (shaders.py --extra)
}

namespace g = bf::render::gfx;
namespace api = bf::render::api;

// The sky as this test drives it. What ours alone has is set and read here and not in sky_run.h: the original's program is
// made of that file too, its pictures are kept by the file's content, and to draw them anew takes 10 GB of memory.
namespace ours {
using namespace bf::render::weather;
struct Only {
  std::function<void(bf::render::weather::Sky::Inputs&)> inputs;  // called with what a frame's passes are given
  std::function<void(const bf::render::weather::Sky&)> after_sky;  // and with the sky as it is after its first pass
  std::function<void(g::IDeviceContext&, g::ITexture*)> after_fog;  // and with the picture as the fog's pass left it
  std::function<void(bf::render::weather::Sky&)> at_end;  // called before a sky that has drawn goes
  // The last frame's lens: what it was given, with the picture as it was before.
  struct Lens {
    g::RefCntAutoPtr<g::ITexture> before;
    uint32_t width = 0, height = 0;
    bool drops = false, glassy = false;
    bf::render::weather::Sky::GlassInputs glass;
  };
  bool keep_lens = false, original_lens = false, half_snow = false, half_haze = false;
  bool sea_covered = false;  // the sea's mask knows what is drawn over it
  bool lens_beside = false;  // the lens into another image in all runs, copied back
  int fog_beside = 0;  // the haze beside the scene: 1 into another image, copied back, 2 without one given
  // The last frame's picture before the falling weather, with it as the original draws it, and by kind.
  struct Kinds {
    g::RefCntAutoPtr<g::ITexture> picture[3];
    bool drawn = false;
    int most = 0;  // kinds with a program of their own in one frame
  };
  Kinds* kinds = nullptr;
  bool by_kind = false;  // and by kind in all runs
  uint64_t fogs_moved = 0;
  g::IRenderDevice* device = nullptr;
  Lens lens;
} inline only;
class Sky : public bf::render::weather::Sky {
 public:
  Sky() { SetLensLean(!only.original_lens); }
  ~Sky() {
    if (drawn_ && only.at_end) only.at_end(*this);
  }
  bool Apply(g::IDeviceContext* context, Inputs& in) {
    drawn_ = true;
    in.snow_half = only.half_snow, in.haze_half = only.half_haze;
    if (only.inputs) only.inputs(in);
    const bool drawn = bf::render::weather::Sky::Apply(context, in);
    if (only.after_sky) only.after_sky(*this);
    return drawn;
  }
  bool Fog(g::IDeviceContext* context, const Inputs& in) {
    if (only.fog_beside) other_of(context, in.color);
    Inputs own = in;
    own.fog_beside |= only.fog_beside != 0;
    sea_covered = only.sea_covered;
    std::function<g::ITexture*()> other;
    if (only.fog_beside == 1) other = [&] { return other_.RawPtr(); };
    const bool drawn = bf::render::weather::Sky::Fog(context, own, other);
    only.fogs_moved += fog_moved();
    g::RefCntAutoPtr<g::ITexture> back(in.color);
    if (fog_moved()) copy_of(context, other_, back);
    if (drawn && only.after_fog) only.after_fog(*context, in.color);
    return drawn;
  }
  bool Lens(g::IDeviceContext* context, g::ITexture* color, uint32_t width, uint32_t height, bool drops, const GlassInputs* glass) {
    if (only.keep_lens) {
      Only::Lens& kept = only.lens;
      kept.width = width, kept.height = height, kept.drops = drops, kept.glassy = glass;
      if (glass) kept.glass = *glass;
      copy_of(context, color, kept.before);
    }
    if (!only.lens_beside) return bf::render::weather::Sky::Lens(context, color, width, height, drops, glass);
    other_of(context, color);
    const bool drawn =
        bf::render::weather::Sky::Lens(context, color, width, height, drops, glass, [&] { return other_.RawPtr(); });
    g::RefCntAutoPtr<g::ITexture> back(color);
    if (lens_moved()) copy_of(context, other_, back);
    return drawn;
  }
  // The other image, of the target's size (a case may change it on its way).
  void other_of(g::IDeviceContext* context, g::ITexture* color) {
    const auto alike = [](const g::TextureDesc& a, const g::TextureDesc& b) { return a.Width == b.Width && a.Height == b.Height; };
    if (!other_ || !alike(other_->GetDesc(), color->GetDesc())) copy_of(context, color, other_);
  }
  static void copy_of(g::IDeviceContext* context, g::ITexture* from, g::RefCntAutoPtr<g::ITexture>& to) {
    g::TextureDesc d = from->GetDesc();
    if (!to || to->GetDesc().Width != d.Width || to->GetDesc().Height != d.Height || to->GetDesc().Format != d.Format) {
      d.Name = "the picture before the lens", d.BindFlags = g::BIND_SHADER_RESOURCE | g::BIND_RENDER_TARGET;
      to.Release(), only.device->CreateTexture(d, nullptr, &to);
    }
    if (!to) return;
    g::CopyTextureAttribs copy(from, g::RESOURCE_STATE_TRANSITION_MODE_TRANSITION, to, g::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->CopyTexture(copy);
  }

 private:
  bool drawn_ = false;
  g::RefCntAutoPtr<g::ITexture> other_;
};
// The weather's particles. In a run with only.kinds a second pool is given the same, with a program of its own for each
// kind. It draws over a copy of the same picture, so that nothing else can make the two differ.
class WeatherParticles : public bf::render::weather::WeatherParticles {
 public:
  using Whole = bf::render::weather::WeatherParticles;
  bool Load(g::IRenderDevice* device, uint32_t slots, uint32_t points) {
    if (only.kinds) {
      other_ = std::make_unique<Whole>();
      other_->ByKind(true, true), DoAll(true);
      if (!other_->Load(device, slots, points)) return false;
    }
    ByKind(only.by_kind, true);
    return Whole::Load(device, slots, points);
  }
  void SetEmitters(const Emitter* emitters, int count) {
    Whole::SetEmitters(emitters, count);
    if (other_) other_->SetEmitters(emitters, count);
  }
  void SetPoints(g::IDeviceContext* context, const float* points, uint32_t count) {
    Whole::SetPoints(context, points, count);
    if (other_) other_->SetPoints(context, points, count);
  }
  bool Apply(g::IDeviceContext* context, const Inputs& in) {
    if (!other_) return Whole::Apply(context, in);
    Only::Kinds& kept = *only.kinds;
    g::ITexture* target = in.target->GetTexture();
    Sky::copy_of(context, target, kept.picture[0]), Sky::copy_of(context, target, kept.picture[2]);
    const bool drawn = Whole::Apply(context, in);
    Sky::copy_of(context, target, kept.picture[1]);
    Inputs again = in;
    again.target = kept.picture[2] ? kept.picture[2]->GetDefaultView(g::TEXTURE_VIEW_RENDER_TARGET) : nullptr;
    kept.drawn = other_->Apply(context, again) == drawn && drawn;
    kept.most = std::max(kept.most, other_->KindsDrawn());
    return drawn;
  }

 private:
  std::unique_ptr<Whole> other_;
};
}  // namespace ours
namespace s = ours;
using Room = api::NightRoom;
using Disco = api::Disco;

#include "sky_run.h"

using namespace weather_test;
using namespace bf::render::weather::test;

namespace {

void feed_bake(s::WetBake& bake, uint64_t id, const weather_test::WetModel& m) {
  s::WetBake::Draw d;
  d.vertices = m.vertices.data(), d.vertex_bytes = uint32_t(m.vertices.size()), d.stride = m.stride;
  d.position = m.position, d.uv = m.uv, d.bone = m.bone, d.position_half = m.position_half, d.uv_32 = m.uv_32;
  d.vertex_address = d.index_address = uint32_t(m.vertices.size());
  d.indices = m.indices.data(), d.index_count = m.count, d.index_32 = m.index_32, d.primitive = m.primitive;
  d.constants = m.constants.data(), d.weapon = m.weapon, d.world_register = m.world_register;
  d.clear.parts = m.clear_parts, d.clear.box_part = m.box_part;
  std::copy(m.box, m.box + 6, d.clear.box);
  bake.feed(id, d);
}

struct OurHost : Host {
  explicit OurHost(Gpu& gpu) : gpu_(gpu) { device = &gpu.gfx; }
  bool frame(const std::function<void(g::IDeviceContext&)>& record) override {
    return wait ? gpu_.frame(record) : gpu_.submit(record);
  }
  bool read(g::ITexture* texture, Field& out) override {
    bf::render::weather::test::Picture p;
    if (!bf::render::weather::test::read(gpu_, texture, p)) return false;
    out.width = p.width, out.height = p.height, out.texels = std::move(p.texels);
    return true;
  }
  g::RefCntAutoPtr<g::IShader> shader(const char* name, g::SHADER_TYPE) override {
    return bf::render::weather::test::shader(gpu_.gfx, s::extra_shaders(), name);
  }
  void strike_view(const float eye[3], const float forward[3], float base) override {
    s::SetStrikeView(eye, forward, base);
    std::copy(eye, eye + 3, eye_), std::copy(forward, forward + 3, forward_), base_ = base;
  }
  void place_strike(const WsParityStrike& strike, float out[3]) override { s::PlaceStrike(strike, eye_, forward_, base_, out); }
  void flashes(int level) override { api::set_flash_level(level); }
  void water(double level) override { s::sky_settings().water_level = level; }
  void clock(double seconds) override {
    // The reference's held clock counts in 100 ns.
    s::Clock::hold(std::chrono::steady_clock::time_point(std::chrono::nanoseconds(std::llround(seconds * 1e7) * 100)));
    s::FrameClock::frame();
  }
  double real_ms() override {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }
  double held_mb() override { return bf::render::weather::test::held_mb(); }
  void wet_feed(int bake, const WetModel& m) override { feed_bake(bake_, uint64_t(bake), m); }
  bool controls_kept() override { return true; }
  g::ITexture* white_grass(g::ITextureView* from, bool srgb, int sixteenths) override {
    const g::TextureDesc& of = from->GetTexture()->GetDesc();
    g::TextureDesc d;
    d.Name = "the grass with snow", d.Type = g::RESOURCE_DIM_TEX_2D, d.Width = of.Width, d.Height = of.Height, d.MipLevels = 0;
    d.Format = srgb ? g::TEX_FORMAT_RGBA8_UNORM_SRGB : g::TEX_FORMAT_RGBA8_UNORM;
    d.BindFlags = g::BIND_SHADER_RESOURCE | g::BIND_RENDER_TARGET, d.MiscFlags = g::MISC_TEXTURE_FLAG_GENERATE_MIPS;
    white_.Release();
    device->CreateTexture(d, nullptr, &white_);
    bool drawn = false;
    if (white_) frame([&](g::IDeviceContext& x) { drawn = grass_.draw(*device, x, from, white_, float(sixteenths) / 16.0f); });
    return drawn ? white_.RawPtr() : nullptr;
  }
  bool wet_get(int bake, WetFrame& out) override {
    s::WetBake::Baked baked;
    if (!bake_.get(*device, uint64_t(bake), baked)) return false;
    out.place = baked.place, out.facing = baked.facing, out.uv_per_metre = baked.uv_per_metre;
    std::copy(baked.down, baked.down + 3, out.down);
    return true;
  }

 private:
  s::WetBake bake_;
  s::WhiteGrass grass_;
  g::RefCntAutoPtr<g::ITexture> white_;
  Gpu& gpu_;
  float eye_[3] = {}, forward_[3] = {}, base_ = 0.0f;
};

// A run of sky_run.h with what ours alone has: what is read of the sky before it goes.
struct OurOptions : RunOptions {
  bool kept = false;  // the maps that the sky keeps are read too
  bool lens = false;  // the last frame's lens is drawn both ways
};
struct OurResult : RunResult {
  bool rainless = false;  // nothing fell anywhere in the last frame (Sky::rainless_world), whatever still is wet
  bool dry = false;  // the last frame was a dry world's (Sky::dry_world), and no place was wetter than this
  float wet_most = 0.0f;
  Field rain_map, cloud_shadow, cube;
  bool lens_drawn = false;
  // The picture before it, by the shorter way, by the longer one, by that once more, and by the shorter into another
  // image.
  Field lens[5];
};
// Only the last views' pictures of the scene stay, 25 MB a frame at 1280 x 720. With those of all cases the program held
// 11 GB at its end, more than a PC with three games on it has left.
void keep_last_views(Pictures& pictures, const Case& c, int frames) {
  static std::vector<std::pair<Case, int>> views;  // and how many frames each has; the last one stands at the end
  constexpr int kFrames = 100;
  std::erase_if(views, [&](const auto& view) {
    const Case& v = view.first;
    if (v.camera != c.camera || v.weapon != c.weapon || v.reflection != c.reflection || v.panes != c.panes) return false;
    frames = std::max(frames, view.second);
    return true;
  });
  views.push_back({c, frames});
  int all = 0;
  for (const auto& view : views) all += view.second;
  for (; all > kFrames && views.size() > 1; views.erase(views.begin())) {
    for (int i = 0; i < views[0].second; ++i) pictures.forget(views[0].first, i);
    all -= views[0].second;
  }
}

OurResult run(Host& host, Pictures& large, const Case& c, const OurOptions& options) {
  OurResult out;
  ours::only.keep_lens = options.lens, ours::only.device = host.device;
  ours::only.at_end = [&](bf::render::weather::Sky& sky) {
    out.rainless = sky.rainless_world(), out.dry = sky.dry_world(), out.wet_most = sky.wet_most();
    if (options.kept) host.read(sky.rain_map(), out.rain_map), host.read(sky.cloud_shadow_map(), out.cloud_shadow), host.read(sky.cube_faces(), out.cube);
    const ours::Only::Lens& lens = ours::only.lens;
    if (!options.lens || !lens.before) return;
    host.read(lens.before, out.lens[0]);
    for (int way = 1; way < 5; ++way) {
      g::RefCntAutoPtr<g::ITexture> picture, beside;
      sky.SetLensLean(way == 1 || way == 4);
      host.frame([&](g::IDeviceContext& x) {
        ours::Sky::copy_of(&x, lens.before, picture);
        if (way == 4) ours::Sky::copy_of(&x, lens.before, beside);
        out.lens_drawn = picture && sky.Lens(&x, picture, lens.width, lens.height, lens.drops,
                                             lens.glassy ? &lens.glass : nullptr, [&] { return beside.RawPtr(); });
      });
      if (sky.lens_moved() == (way == 4)) host.read(way == 4 ? beside : picture, out.lens[way]);
    }
  };
  static_cast<RunResult&>(out) = weather_test::run(host, large, c, options);
  // (All hooks are for one run: one that spoils a picture must not spoil the next.)
  ours::only.inputs = {}, ours::only.after_fog = {}, ours::only.at_end = {};
  ours::only.keep_lens = false, ours::only.lens = {};
  keep_last_views(large, c, options.still || c.changing ? 1 : options.frames ? options.frames : c.frames);
  return out;
}

bool load(const std::string& path, Picture& out) {
  std::FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return false;
  uint32_t size[2] = {};
  bool ok = std::fread(size, 4, 2, f) == 2 && size[0] && size[0] < 16384 && size[1] && size[1] < 16384;
  if (ok) {
    out.width = size[0], out.height = size[1];
    out.texels.resize(size_t(size[0]) * size[1] * 4);
    ok = std::fread(out.texels.data(), 4, out.texels.size(), f) == out.texels.size();
  }
  std::fclose(f);
  return ok;
}

struct Apart {
  uint64_t other = 0, seen = 0;  // of the numbers: not equal, and by 0.004 or more (a level of 255)
  float worst = 0.0f;
  double mean = 0.0;
};
Apart apart(const Field& a, const Field& b) {
  Apart out;
  for (size_t i = 0; i < a.texels.size() && i < b.texels.size(); ++i) {
    const float d = std::fabs(a.texels[i] - b.texels[i]);
    out.other += d != 0.0f, out.seen += !(d < 0.004f), out.worst = std::max(out.worst, d), out.mean += d;
  }
  out.mean /= double(std::max<size_t>(a.texels.size(), 1));
  return out;
}
// What stands for a difference that anybody can see: a twentieth of the numbers by 0.004 or more.
bool far_apart(const Apart& a, const Field& of) { return a.seen * 20 > of.texels.size(); }

// The time a pass takes when nothing else uses the GPU: other programs only add to it, so the fastest tenth is taken.
double undisturbed(std::vector<double> v) {
  if (v.empty()) return 0.0;
  std::sort(v.begin(), v.end());
  return v[v.size() / 10];
}

// What each draw, dispatch and copy of a frame takes of the card, by the name of its pipeline or its texture and by the
// size it draws (--parts): one program draws the view's clouds, their shadow map in every third frame, and the sky's cube.
// Each waits for the one before it, so that it has the card to itself.
class Parts {
 public:
  explicit Parts(Gpu& gpu) : gpu_(gpu) {
    gpu_.context->set_watch([this](const char* name, uint32_t width, uint32_t height, bool before) {
      if (!before) return gpu_.context->EndQuery(marks_[used_++].query);
      if (used_ == marks_.size()) {
        g::QueryDesc d;
        d.Name = "part time", d.Type = g::QUERY_TYPE_DURATION;
        marks_.emplace_back();
        gpu_.gfx.CreateQuery(d, &marks_.back().query);
      }
      marks_[used_].name = name;
      if (width) marks_[used_].name += " " + std::to_string(width) + " x " + std::to_string(height);
      gpu_.context->BeginQuery(marks_[used_].query);
    });
  }
  ~Parts() { gpu_.context->set_watch({}); }

  void frame(bool timed, int way = 0) {
    std::map<std::string, Row>& rows_ = ways_[way].rows;
    std::map<std::string, double> now;
    std::map<std::string, int> times;
    for (size_t i = 0; timed && i < used_; ++i) {
      g::QueryDataDuration data;
      if (!marks_[i].query->GetData(&data, sizeof(data)) || !data.Frequency) continue;
      now[marks_[i].name] += double(data.Duration) * 1000.0 / double(data.Frequency), ++times[marks_[i].name];
    }
    used_ = 0;
    for (const auto& [name, ms] : now) rows_[name].ms.push_back(ms), rows_[name].times += times[name];
    ways_[way].frames += timed;
  }
  // What the ways took, each with its frames' mean, the parts by the first one's time.
  void compare(const char* of, std::initializer_list<const char*> names) {
    std::map<std::string, std::vector<double>> ms;
    std::vector<double> all(names.size());
    for (size_t w = 0; w < names.size(); ++w)
      for (const auto& [name, row] : ways_[w].rows) {
        const double one = undisturbed(row.ms) * double(row.ms.size()) / double(ways_[w].frames);
        ms[name].resize(names.size()), ms[name][w] = one, all[w] += one;
      }
    std::printf("%-44s", of);
    for (const char* name : names) std::printf(" %14s", name);
    std::printf("\n  %-42s", "all of it, ms");
    for (const double one : all) std::printf(" %14.3f", one);
    std::vector<std::pair<std::string, std::vector<double>>> order(ms.begin(), ms.end());
    std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.second[0] > b.second[0]; });
    for (const auto& [name, row] : order) {
      if (*std::max_element(row.begin(), row.end()) < 0.02) continue;
      std::printf("\n  %-42s", name.c_str());
      for (const double one : row) std::printf(" %14.3f", one);
    }
    std::printf("\n");
    std::fflush(stdout);
    for (Way& w : ways_) w = {};
  }
  void print(const char* of) {
    std::map<std::string, Row>& rows_ = ways_[0].rows;
    uint64_t& frames_ = ways_[0].frames;
    std::vector<std::pair<double, std::string>> order;
    double all = 0.0;
    for (const auto& [name, row] : rows_) {
      // (A part of some frames only: its mean over all of them.)
      const double ms = undisturbed(row.ms) * double(row.ms.size()) / double(frames_);
      order.emplace_back(ms, name), all += ms;
    }
    std::sort(order.rbegin(), order.rend());
    std::printf("%s: %.3f ms in all\n", of, all);
    for (const auto& [ms, name] : order)
      std::printf("  %7.3f ms %5.1f%% %6.1f times  %s\n", ms, 100.0 * ms / all, double(rows_[name].times) / double(frames_), name.c_str());
    std::fflush(stdout);
    rows_.clear(), frames_ = 0;
  }

 private:
  struct Mark {
    g::RefCntAutoPtr<g::IQuery> query;
    std::string name;
  };
  struct Row {
    std::vector<double> ms;
    uint64_t times = 0;
  };
  Gpu& gpu_;
  std::vector<Mark> marks_;
  size_t used_ = 0;
  struct Way {
    std::map<std::string, Row> rows;
    uint64_t frames = 0;
  };
  std::array<Way, 3> ways_;
};

// A pass's times in the reference: the GPU's and the CPU's, milliseconds.
// In ten minutes of weather no run is the last one's, in the original neither: the card adds up what moves the storm's
// air in an order of its own, and small differences grow in it as in real weather. How far two runs of the same program
// lay apart at most, of five runs of each (23 December 2026): the mean, and the share of the texels over the limit.
struct Scatter {
  const char* name;
  double mean, share;
};
constexpr Scatter kScatters[] = {
    {"light", 0.0029, 0.040},        {"round2_clear", 0.156, 0.321},    {"round2_storm", 0.0085, 0.128},
    {"round2_fog", 0.118, 0.607},    {"round2_hurricane", 0.0029, 0.039}, {"sky", 0.015, 0.35},
    {"over", 0.015, 0.35},           {"fog", 0.0029, 0.039},            {"falling", 0.0029, 0.039},
    {"lens", 0.0029, 0.039},         {"rays", 0.0029, 0.039},           {"storm_flow", 24.5, 0.94},
    {"storm_convection", 0.0026, 0.244},
};

std::map<std::string, std::pair<double, double>> times_of(const std::string& path) {
  std::map<std::string, std::pair<double, double>> out;
  std::ifstream in(path);
  std::string name, pass;
  double gpu, cpu;
  while (in >> name >> pass >> gpu >> cpu) out[name + " " + pass] = {gpu, cpu};
  return out;
}

// The truck's bake with its controls named: all of part 3, and of part 1 what lies in the box. Not the body.
void controls(const Field& f) {
  uint64_t count[3][3] = {};  // body, part 3, part 1: empty, no control, control
  for (uint32_t i = 0; i < f.width * f.height; ++i) {
    const float u = (float(i % f.width) + 0.5f) / float(f.width), v = (float(i / f.width) + 0.5f) / float(f.height);
    const int part = u > 0.64f && v < 0.4f ? 1 : v > 0.64f ? 2 : 0;
    const int kind = int(std::lround(f.texels[size_t(i) * 4 + 3]));
    if (kind >= 0 && kind < 3) ++count[part][kind];
  }
  expect(count[0][1] > 1000 && !count[0][2], "a wet truck: no control on its body");
  expect(count[1][2] > 1000 && !count[1][1], "a wet truck: a part named is a control all over");
  expect(count[2][1] > 1000 && count[2][2] > 1000, "a wet truck: a part named with a box is one only inside it");
}

// The light under a storm's clouds is read back from the card. A stop of the program does not make the reading old, and
// neither do two frames a second: the light stays what it was. When the sky is no longer drawn, it does go.
void light_after_stops(OurHost& host, Pictures& pictures, uint32_t width, uint32_t height) {
  Case c{"a stop"};
  c.hour = 14.0, c.cover = 1.0f, c.weather = 0.95f;
  s::Sky sky;
  settings(c, sky);
  double now = 9000.0;
  host.clock(now);
  if (!sky.Load(host.device)) return expect(false, "after a stop: the sky loads");
  const Pictures::Frame& frame = pictures.of(c, 0);
  const auto draw = [&] {
    s::Sky::Inputs in = inputs(c, frame.camera, now - 1800.0, width, height);
    in.fog_full = in.cloud_full = true;
    in.color = pictures.color;
    in.depth_srv = const_cast<g::ITexture*>(frame.depth.RawPtr())->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE);
    bool drawn = false;
    host.frame([&](g::IDeviceContext& x) { drawn = sky.Apply(&x, in); });
    return drawn;
  };
  for (const double give_up = host.real_ms() + 120000.0; !draw();)
    if (host.real_ms() > give_up) return expect(false, "after a stop: the sky draws");
  // How bright the game's sun is, 1 on a clear day.
  const auto sun = [&] { return s::SkyLightUnderClouds(c.hour, 0.0f).key[1] / s::SkyLightAt(c.hour, 0.0f).key[1]; };
  for (int i = 0; i < 150; ++i) host.clock(now += 1.0 / 60.0), draw();
  const float before = sun();
  host.clock(now += 3.0);
  const float after = sun();
  draw();
  float least = after, most = after;
  for (int i = 0; i < 30; ++i) host.clock(now += 0.5), least = std::min(least, sun()), most = std::max(most, sun()), draw();
  for (int i = 0; i < 60; ++i) host.clock(now += 1.0 / 20.0);
  const float gone = sun();
  std::printf("the sun's light under the storm %.3f, after a stop of 3 s %.3f, at two frames a second %.3f to %.3f, without a "
              "sky %.3f\n", before, after, least, most, gone);
  expect(before < 0.6f, "the storm's clouds take most of the sun's light");
  expect(after == before, "a stop of three seconds leaves the light as it was");
  expect(least > before - 0.05f && most < before + 0.05f, "two frames a second leave the light as it was");
  expect(gone > 0.99f, "with no sky drawn the light is a clear day's again");
}

// The sun's gleam on the sea (game/sea_gleam.h) beside the original's one factor for all of the sea's light, over the hours
// of a day, the weather's strength and all that clouds can take: the same number as long as they leave the sun whole, never
// more, no jump while they come and go, and none of it under a closed sky.
void the_seas_gleam() {
  using bf::render::weather::sea_gleam;
  uint64_t numbers = 0, clear = 0, same = 0, more = 0;
  float worst = 0.0f, worst_sun = 0.0f, storm = 0.0f, storm_was = 0.0f, storm_sun = 0.0f;
  for (int quarter = 0; quarter < 96; ++quarter) {
    const double hour = quarter / 4.0;
    for (const float weather : {0.0f, 0.35f, 0.7f, 1.0f}) {
      s::SkyLight last{};
      float last_gleam = 0.0f;
      for (int i = 0; i <= 400; ++i) {
        s::SetOvercastLight(float(i) / 400.0f);
        const s::SkyLight at = s::SkyLightUnderClouds(hour, weather);
        const float sun = 0.2126f * at.key[0] + 0.7152f * at.key[1] + 0.0722f * at.key[2], gleam = sea_gleam(at, hour);
        ++numbers;
        // 0.3 of the sun or more comes through: it is whole (D295). By night the clouds take nothing.
        if (i <= 280 || at.sun_elevation < -3.0f) ++clear, same += gleam == at.sea;
        more += gleam > at.sea;
        if (i) {
          const float was_sun = 0.2126f * last.key[0] + 0.7152f * last.key[1] + 0.0722f * last.key[2];
          worst = std::max(worst, std::fabs(gleam - last_gleam)), worst_sun = std::max(worst_sun, std::fabs(sun - was_sun));
        }
        if (hour == 16.0 && weather == 1.0f && i == 400) storm = gleam, storm_was = at.sea, storm_sun = sun;
        last = at, last_gleam = gleam;
      }
    }
  }
  s::SetOvercastLight(-1.0f);
  std::printf("the sea's gleam: %llu numbers, %llu of %llu the original's while the sun is whole, %llu more than it; the "
              "largest step for 1/400 more cloud %.4f (the land's sun %.4f); at 16:00 under a closed sky %.3f in place of %.3f (the "
              "land's sun %.3f)\n",
              static_cast<unsigned long long>(numbers), static_cast<unsigned long long>(same), static_cast<unsigned long long>(clear),
              static_cast<unsigned long long>(more), worst, worst_sun, storm, storm_was, storm_sun);
  expect(clear && same == clear, "the sea's gleam is the original's as long as the clouds leave the sun whole, and by night");
  expect(!more, "it is never more than the original's");
  expect(worst < 1.25f * worst_sun, "it goes and comes back as smoothly as the land's sun");
  expect(storm < 0.01f && storm_was > 0.2f, "a closed sky leaves none of it, where the original leaves the sea's one factor");
}

// What smoke, spray and a splash take of the sun and the sky (game/effect_light.h) beside the original's one factor and the
// land's light, over the hours, the weathers and the clouds.
void the_effects_light() {
  using namespace bf::render::weather;
  uint64_t clear = 0, same = 0, more = 0;
  float worst = 0.0f, worst_land = 0.0f, off = 0.0f, storm = 0.0f, storm_was = 0.0f, storm_land = 0.0f;
  for (int quarter = 0; quarter < 96; ++quarter) {
    const double hour = quarter / 4.0;
    for (const float weather : {0.0f, 0.35f, 0.7f, 1.0f}) {
      float last[6] = {};
      for (int i = 0; i <= 400; ++i) {
        s::SetOvercastLight(float(i) / 400.0f);
        const s::SkyLight at = s::SkyLightUnderClouds(hour, weather);
        const EffectLight e = effect_light(at, hour);
        const float factor = effect_factor(at.key[0], at.sky[0]);
        const float now[6] = {factor * e.sun[0], factor * e.sky[0], factor * e.ground[0], at.key[0], at.sky[0], at.ground[0]};
        if (i <= 280 || at.sun_elevation < -3.0f) {
          ++clear;
          bool whole = true;
          for (int k = 0; k < 3; ++k) whole = whole && e.sun[k] == 1.0f && e.sky[k] == 1.0f && e.ground[k] == 1.0f;
          same += whole;
        }
        more += e.sun[0] > 1.0f;
        for (int k = 0; i && k < 3; ++k) {
          worst = std::max(worst, std::fabs(now[k] - last[k])), worst_land = std::max(worst_land, std::fabs(now[k + 3] - last[k + 3]));
        }
        // Under a closed sky by day the land's own light, and never more of the sun than the original's.
        if (i == 400 && at.sun_elevation > 10.0f && s::SunThroughClouds(hour) == 0.0f) {
          for (int k = 0; k < 3; ++k) off = std::max(off, std::fabs(now[k] - (k ? now[k + 3] : std::min(now[3], factor))));
        }
        if (hour == 16.0 && weather == 1.0f && i == 400) storm = now[0], storm_was = factor, storm_land = now[3];
        std::copy(now, now + 6, last);
      }
    }
  }
  s::SetOvercastLight(-1.0f);
  std::printf("the effects' light: %llu of %llu the original's while the sun is whole, %llu with more sun than it; the largest step for "
              "1/400 more cloud %.4f (the land's light %.4f); under a closed sky %.6f off the land's at the most; at 16:00 the sun "
              "%.3f in place of %.3f (the land's %.3f)\n",
              static_cast<unsigned long long>(same), static_cast<unsigned long long>(clear), static_cast<unsigned long long>(more),
              worst, worst_land, off, storm, storm_was, storm_land);
  expect(clear && same == clear, "smoke, spray and splashes are the original's as long as the clouds leave the sun whole, and by night");
  expect(!more, "they never have more of the sun than the original's");
  expect(worst < 1.5f * worst_land, "their light changes as smoothly as the land's");
  expect(off < 1e-4f && storm < 0.5f * storm_was, "a closed sky leaves them the land's light, less than half of the original's sun");
}

// The hours on the Isle of Arran (../game/arran_hours.h): a plain day's light in the place of the level's late afternoon.
void the_hours_on_arran() {
  using namespace bf::render::weather;
  float worst = 0.0f, worst_was = 0.0f, land = 0.0f, mist = 0.0f, sea = 0.0f, last[9] = {}, last_was[9] = {};
  s::SetOvercastLight(-1.0f);
  for (int minute = 0; minute < 24 * 60; ++minute) {
    const s::SkyLight was = s::SkyLightUnderClouds(minute / 60.0, 0.0f);
    s::SkyLight at = was;
    arran_hours(at);
    const EffectLight e = arran_effects(at);
    const float factor = effect_factor(at.key[0], at.sky[0]), night = arran_night(at.sun_elevation);
    for (int i = 0; i < 9; ++i) {
      const float* const now = i < 3 ? at.key : i < 6 ? at.sky : at.ground;
      const float* const before = i < 3 ? was.key : i < 6 ? was.sky : was.ground;
      if (minute) {
        worst = std::max(worst, std::fabs(now[i % 3] - last[i]));
        worst_was = std::max(worst_was, std::fabs(before[i % 3] - last_was[i]));
      }
      last[i] = now[i % 3], last_was[i] = before[i % 3];
    }
    for (int i = 0; i < 3; ++i) {
      if (night == 0.0f) land = std::max(land, std::fabs(factor * e.sky[i] - at.sky[i]));
      if (night == 1.0f) mist = std::max(mist, factor * e.sky[i] / at.sky[i]);
    }
    const float own = 0.2126f * was.key[0] + 0.7152f * was.key[1] + 0.0722f * was.key[2];
    sea = std::max(sea, std::fabs(at.sea - (was.sea < 0.0f ? std::min(own, 1.0f) : was.sea)));
  }
  std::printf("the hours on Arran: the largest step in a minute %.4f (the hour's own %.4f); smoke by day %.6f off the land's light at the "
              "most, by night %.3f of it; the sea %.6f off its own\n", worst, worst_was, land, mist, sea);
  expect(worst < 2.5f * worst_was, "the hours on the Isle of Arran pass as smoothly as everywhere");
  expect(land < 1e-4f && mist > 0.3f && mist < 0.5f, "smoke and mist there have the land's light by day and less than half of it by night");
  expect(sea < 1e-5f, "the sea round it keeps the hour's brightness");
}

// What the clouds' savings save (--by-turns). Each way draws a dozen frames and then the next one does, so that the card's
// clock and what else runs on it meet all alike; the first three of a dozen are not counted.
void by_turns(Gpu& gpu, OurHost& host, Pictures& pictures, OurOptions options, const std::string& only, bool snow, bool haze) {
  constexpr int kEach = 12;
  Parts parts(gpu);
  int frame = -1;
  bool low = false;
  options.on_frame = [&](bool timed) {
    if (timed) return parts.frame(frame % kEach >= 3, frame / kEach % (snow || haze ? 2 : 3));
    parts.frame(false), ++frame;
  };
  if (snow || haze) {  // the lying snow, or the haze, in all of the pixels and in half of them
    options.full = false;
    for (const Case& c : cases()) {
      if (!among(only, c.name)) continue;
      s::only.inputs = [&](s::Sky::Inputs& in) {
        const bool half = std::max(frame, 0) / kEach % 2;
        in.snow_half = half || haze, in.haze_half = half && haze;
      };
      expect(run(host, pictures, c, options).ok, std::string(c.name) + ": the sky draws");
      parts.compare(c.name, {"whole", "half"});
    }
    return;
  }
  for (const Case& c : cases())
    for (const bool half : {true, false}) {
      if (!among(only, c.name)) continue;
      low = half;
      s::only.inputs = [&](s::Sky::Inputs& in) {
        const int way = std::max(frame, 0) / kEach % 3;
        in.cloud_reach = way != 0, in.cloud_storm_kept = way == 0, in.cloud_long = way == 0, in.cloud_tiles = way == 2, in.checker_clouds = low;
      };
      const std::string what = std::string(c.name) + (half ? ", as on Low" : ", as on Medium");
      expect(run(host, pictures, c, options).ok, what + ": the sky draws");
      parts.compare(what.c_str(), {"the old way", "without the tiles", "all"});
    }
}

// Under a sky without any cloud nothing of the clouds is made (Sky::Inputs::clear_sky): the picture is the same to the bit,
// with the clouds of Low too, and after clouds that were there and went. (In flight a handful of the haze's numbers may be
// rounded the other way, by the last step of a half: the empty shadow map lies elsewhere, and its edge is blended.) Where clouds come again, what is kept over frames
// begins anew, and a few frames later the picture is as near as the light store's turn of rows leaves it.
void a_clear_sky(OurHost& host, Pictures& pictures, OurOptions options) {
  options.full = options.still = false, options.wait = options.kept = true, options.frames = 0;
  const auto same = [&](const Case& c, const std::string& what, const std::function<float(int)>& cover, float most, uint32_t spoiled = 0) {
    int frame = -1;
    options.on_frame = [&](bool) { ++frame; };
    OurResult with[3];  // (as before, with ours, as before once more)
    for (int i = -1; i < 3; ++i) {
      frame = -1;
      s::only.inputs = [&, i](s::Sky::Inputs& in) {
        in.coverage = cover(std::max(frame, 0)), in.world_snaps = uint32_t(std::max(frame, 0)) + 1;  // (no easing of the layers)
        in.clear_sky = i == 1, in.spoiled = i == 1 ? spoiled : 0;
      };
      OurResult r = run(host, pictures, c, options);
      if (i >= 0) with[i] = std::move(r);
    }
    options.on_frame = {}, s::only.inputs = {};
    if (!with[0].ok || !with[1].ok || !with[2].ok) return expect(false, what + ": the sky draws");
    std::printf("%-44s", what.c_str());
    bool seen = false;
    const auto alike = [&](const Field& a, const Field& b, const char* of, const Field& again, bool rounded = false) {
      uint64_t other = 0, own = 0, more = 0;  // (more: by more than the last step of the picture's 16 bit numbers)
      float worst = 0.0f;
      for (size_t i = 0; i < a.texels.size() && i < b.texels.size(); ++i) {
        own += i < again.texels.size() && std::memcmp(&a.texels[i], &again.texels[i], 4) != 0;
        const bool differ = std::memcmp(&a.texels[i], &b.texels[i], 4) != 0;
        const float large = std::max(std::fabs(a.texels[i]), std::fabs(b.texels[i]));
        more += differ && !(std::fabs(a.texels[i] - b.texels[i]) <= 1.01f * std::ldexp(1.0f, std::max(std::ilogb(std::max(large, 1e-30f)), -14) - 10));
        other += differ, worst = differ ? std::max(worst, std::fabs(a.texels[i] - b.texels[i])) : worst;
      }
      std::printf(" %s: %llu of %zu numbers differ, by %.5f at the most, %llu by more than a rounding step (without it twice %llu);", of, static_cast<unsigned long long>(other), a.texels.size(), worst, static_cast<unsigned long long>(more),
                  static_cast<unsigned long long>(own));
      seen = seen || other * 20 > a.texels.size();
      if (!spoiled) expect(!a.texels.empty() && a.texels.size() == b.texels.size() && (most > 0.0f ? worst <= most : rounded ? more * 5000 <= a.texels.size() && worst < 0.004f : !other), what + ": " + of);
    };
    alike(with[0].after[kSky], with[1].after[kSky], "the sky", with[2].after[kSky]), alike(with[0].after[kFog], with[1].after[kFog], "the haze", with[2].after[kFog], true);
    if (most == 0.0f) alike(with[0].cloud_shadow, with[1].cloud_shadow, "the clouds' shadows", with[2].cloud_shadow), alike(with[0].cube, with[1].cube, "the cube", with[2].cube);
    std::printf("\n");
    std::fflush(stdout);
    if (spoiled) expect(seen, what + ": it is seen");
  };
  for (const bool low : {false, true})
    for (const int camera : {3, 10, 1, 5}) {
      Case c{"a clear sky"};
      c.hour = camera == 5 ? 6.6 : 14.0, c.cover = 0.0f, c.camera = camera, c.water = true, c.frames = 24, c.checker = low, c.wakes = camera == 1;
      const std::string what = "a clear sky: camera " + std::to_string(camera) + (low ? ", as on Low" : "");
      same(c, what, [](int) { return 0.0f; }, 0.0f);
      if (camera != 3) continue;
      same(c, what + ", the clouds went", [](int frame) { return frame < 10 ? 0.4f : 0.0f; }, 0.0f);
      c.frames = 48;
      same(c, what + ", the clouds come", [](int frame) { return frame < 12 ? 0.0f : std::min(0.02f * float(frame - 12), 0.4f); }, 0.1f);
      c.frames = 120;
      if (!low) same(c, what + ", two seconds", [](int) { return 0.0f; }, 0.0f);
      c.frames = 24;
      if (!low) same(c, what + ", clouds called none", [](int) { return 0.4f; }, 0.0f, 8);
    }
}

// The map of where the clouds can be (../../sky/cloud_reach.h) saves the march's work and nothing else: the picture is the
// same without it, under any cover, height, kind and rain, from the ground, inside and over the clouds, on the way through
// them, and while the weather changes. So are the clouds' shadow map, which asks it too, and the sky's cube.
void the_clouds_reach(OurHost& host, Pictures& pictures, OurOptions options, const std::string& only) {
  const bool first = options.reach;  // (with --without-map the test tests itself: two runs without it are the same too)
  options.frames = 0, options.still = false, options.kept = options.wait = true;
  // (As the game draws, by the frame's variants: only they are told the long way, CV_SHORT. The whole program, that draws
  // until they are made, is the same on both sides but for the map: until 26 December 2026 it alone was compared here.)
  const auto same = [&](const Case& c, const std::string& what, bool whole = false) {
    options.full = whole;
    OurResult with[2];
    // (Once before: the light that the clouds leave to the world goes on from the case before. And up to three times: about one
    // picture in ten has a haze that is rounded otherwise, with the map and without it, and the next one is as before. GUESS:
    // that light is read back from the card and now and then comes a picture sooner or later. A real difference comes each time.)
    for (int again = 0; again < 3; ++again) {
      for (int i = -1; i < 2; ++i) {
        options.reach = !i && first;
        OurResult r = run(host, pictures, c, options);
        if (i >= 0) with[i] = std::move(r);
      }
      if (c.fluid || !with[0].ok || !with[1].ok || !apart(with[0].after[kFog], with[1].after[kFog]).other) break;
    }
    if (!with[0].ok || !with[1].ok) return expect(false, what + ": the sky draws");
    // (The fluid's particles in a storm are never twice the same to the bit: two runs without the map differ so much too.)
    const bool fluid = c.fluid;
    std::printf("%-44s %u maps;", what.c_str(), with[0].reach_maps);
    const auto alike = [&](const Field& a, const Field& b, const char* of, float size) {
      uint64_t other = 0;
      float worst = 0.0f, most = 0.0f;
      for (size_t i = 0; i < a.texels.size() && i < b.texels.size(); ++i) {
        const float d = std::fabs(a.texels[i] - b.texels[i]);
        other += d != 0.0f, worst = std::max(worst, d), most = std::max(most, a.texels[i]);
      }
      std::printf(" %s: %llu of %zu numbers differ, by %.5f at the most;", of, static_cast<unsigned long long>(other), a.texels.size(), worst);
      expect(most > 0.0f && a.texels.size() == b.texels.size() && (fluid ? worst < 0.04f * size && other * 100 < a.texels.size() : other == 0),
             what + ": the same without the map: " + of);
    };
    alike(with[0].after[kSky], with[1].after[kSky], "the sky", 1.0f);
    alike(with[0].after[kFog], with[1].after[kFog], "the haze", 1.0f);
    alike(with[0].cloud_shadow, with[1].cloud_shadow, "the clouds' shadows", 1e5f);
    alike(with[0].cube, with[1].cube, "the cube", 1.0f);
    std::printf("\n");
    std::fflush(stdout);
    if (first) expect(with[0].reach_maps > 0, what + ": the march asks the map");
    // (Can it fail? A march with a map that says nowhere has no clouds, and the one without the map does not ask it.)
    if (first && !whole && (c.name == std::string("fast_clouds") || c.name == std::string("fast_storm"))) {
      for (const bool ours : {false, true}) {
        options.reach = ours;
        s::only.inputs = [](s::Sky::Inputs& in) { in.spoiled = 4; };
        const OurResult wrong = run(host, pictures, c, options);
        const Field& right = with[1].after[kSky];
        if (ours) expect(far_apart(apart(wrong.after[kSky], right), right), what + ": spoiled, it is seen");
        else expect(!apart(wrong.after[kSky], right).other, what + ": without ours there is nothing of ours to spoil");
      }
    }
  };
  for (const float cover : {0.05f, 0.2f, 0.35f, 0.5f, 0.65f, 0.8f, 1.0f})
    for (const int camera : {3, 10, 1}) {
      if (!only.empty()) continue;
      Case c{"the clouds' reach"};
      c.hour = 11.0 + 4.0 * cover, c.cover = cover, c.camera = camera, c.water = true, c.frames = 12;
      c.cloud_height = camera == 10 ? 600.0f : 250.0f, c.wind = camera == 1 ? 0.9f : 0.3f;
      char what[96];
      std::snprintf(what, sizeof(what), "the clouds' reach: cover %.2f, camera %d", cover, camera);
      same(c, what);
      if (cover == 0.5f) {
        c.rain_here = 0.7f, c.weather = 0.5f, c.layers = 1;
        same(c, std::string(what) + ", rain");
      }
    }
  for (const Case& c : cases())
    for (const char* name : {"flight", "wakes", "fast_clouds", "respawn", "storm", "snow", "rain_cover", "fast_storm", "hurricane", "blizzard", "sea"})
      if (!std::strcmp(c.name, name) && (only.empty() || among(only, name))) {
        same(c, std::string("the clouds' reach: ") + name);
        if (c.name == std::string("fast_clouds") || c.name == std::string("fast_storm") || c.name == std::string("rain_cover"))
          same(c, std::string("the clouds' reach, the whole program: ") + name, true);
      }
}

// The fog's variants leave out more here than the original's and work out their heavy parts in another order (docs/r2d/sky.md,
// "What the fog costs"). The picture of every case is the same with the original's variants, but for a rounding. A case
// that differs is drawn once more with the leaner ones: a storm's fluid is never twice the same.
// (The rain map's channel 1 is how wet the ground is, 0 how hard it rains.)
float wettest(const Field& map, size_t channel = 1) {
  float most = 0.0f;
  for (size_t i = channel; i < map.texels.size(); i += 4) most = std::max(most, map.texels[i]);
  return most;
}
void the_fog_leaner(OurHost& host, Pictures& pictures, OurOptions options, const std::string& only) {
  options.full = options.still = false, options.wait = options.kept = true, options.frames = 0;
  // Snow and rain on what stands on the ground too, from near: the scenes themselves look at the ground most.
  std::vector<Case> all(cases().begin(), cases().end());
  struct Near {
    const char *name, *of;
    int camera;
  };
  static constexpr Near near_by[] = {{"snow_under_slab", "snow", 2}, {"snow_houses", "snow", 13}, {"snow_slab", "snow", 14},
                                     {"rain_under_slab", "rain_cover", 2}, {"rain_houses", "rain_cover", 13}, {"rain_slab", "rain_cover", 14}};
  for (const Near& n : near_by)
    for (Case c : cases())
      if (std::string(n.of) == c.name) c.name = n.name, c.camera = n.camera, all.push_back(c);
  // And after a rain: the ground is wet, and nothing falls any more.
  for (Case c : cases())
    if (!std::strcmp(c.name, "wet_ground")) c.name = "after_rain", c.rain_here = 0.0f, c.ground_wet = 0.9f, all.push_back(c);
  for (const Case& c : all) {
    if (c.changing || (!only.empty() && !among(only, c.name))) continue;
    OurResult with[2];
    // (Once before: the light that the clouds leave to the world goes on from the case before.)
    for (int i = -1; i < 2; ++i) {
      options.lean = i != 1;
      OurResult r = run(host, pictures, c, options);
      if (i >= 0) with[i] = std::move(r);
    }
    const std::string what = std::string("the leaner fog: ") + c.name;
    if (!with[0].ok || !with[1].ok) {
      expect(false, what + ": the sky draws");
      continue;
    }
    const Field &a = with[0].after[kFog], &b = with[1].after[kFog];
    const Apart both = apart(a, b);
    Apart self;
    if (both.other) {
      options.lean = true;
      const OurResult again = run(host, pictures, c, options);
      self = apart(a, again.after[kFog]);
    }
    std::printf("%-34s %8llu of %zu numbers differ, %llu by 0.004 or more, by %.5f at the most", what.c_str(),
                static_cast<unsigned long long>(both.other), a.texels.size(), static_cast<unsigned long long>(both.seen), both.worst);
    if (both.other)
      std::printf("; by itself %llu, %llu, %.5f", static_cast<unsigned long long>(self.other),
                  static_cast<unsigned long long>(self.seen), self.worst);
    std::printf("\n");
    std::fflush(stdout);
    expect(!a.texels.empty() && a.texels.size() == b.texels.size() && both.seen * 10000 < a.texels.size() + 20000 * self.seen,
           what + ": the same picture");
    // Can this comparison fail? Ours drawn wrong on purpose is another picture, and without ours nothing is changed by that:
    // so there it draws the original's text, whatever lies on the ground. (Until 25 December 2026 the lying snow had our
    // programs on both sides, and every comparison in snow passed.)
    for (const uint32_t which : {1u, 2u}) {
      if (std::strcmp(c.name, "day") && std::strcmp(c.name, "rain_cover") && std::strcmp(c.name, "snow")) break;
      if (which == 2 && std::strcmp(c.name, "snow")) break;
      const auto spoil = [&](bool lean) {
        options.lean = lean;
        s::only.inputs = [&](s::Sky::Inputs& in) { in.spoiled = which; };
        return run(host, pictures, c, options);
      };
      const OurResult other = spoil(false), wrong = spoil(true);
      const std::string part = which == 2 ? ", the lying snow's own pass" : "";
      expect(far_apart(apart(wrong.after[kFog], b), b), what + part + ": spoiled, it is seen");
      expect(!apart(other.after[kFog], b).other, what + part + ": without ours there is nothing of ours to spoil");
    }
    // No wet look and no rain are in the haze of a day that has neither, and only there.
    const float soaked = wettest(with[0].rain_map);
    expect(!with[0].rain_map.texels.empty() && soaked <= with[0].wet_most, what + ": no place is wetter than the processor has it");
    const bool fair = c.weather <= 0.4f && c.rain_here <= 0.0f && c.ground_wet <= 0.0f && c.temperature > 2.0f && c.snow_cover <= 0.0f && !c.storm_type;
    if (!c.round_at) expect(with[0].dry == fair, what + (fair ? ": a dry world" : ": not a dry world"));
    if (with[0].dry) expect(soaked < 0.002f, what + ": and nothing in it is wet");
    // Where nothing falls any more the wet look stays and the rain is left out of the haze: the case that stands for it.
    if (with[0].rainless) expect(wettest(with[0].rain_map, 0) == 0.0f, what + ": nothing falls, and it rains on no place of the map");
    if (with[0].rainless && !with[0].dry) std::printf("%-34s has wet ground, and nothing falls\n", what.c_str());
    if (!std::strcmp(c.name, "after_rain")) expect(with[0].rainless && !with[0].dry, what + ": the ground is wet and nothing falls");
  }
}

// The lens leaves the cells without a drop early, and works out no reflection where no pane is. Its picture is the same: both
// ways draw over the picture that the last frame's lens was given, with one state of one sky, and the longer way twice.
void the_lens_leaner(OurHost& host, Pictures& pictures, OurOptions options, const std::string& only) {
  options.full = options.still = false, options.wait = options.lens = true, options.frames = 0;
  int drawn = 0;
  for (const Case& c : cases()) {
    if (c.changing || (!only.empty() && !among(only, c.name))) continue;
    const OurResult r = run(host, pictures, c, options);
    if (!r.lens_drawn) continue;
    const std::string what = std::string("the leaner lens: ") + c.name;
    const Field &before = r.lens[0], &lean = r.lens[1], &full = r.lens[2];
    const Apart did = apart(before, full), both = apart(full, lean), self = apart(full, r.lens[3]),
                beside = apart(lean, r.lens[4]);
    std::printf("%-34s %8llu of %zu numbers are the lens's; %llu differ, by %.5f at the most; the longer way by itself %llu\n", what.c_str(),
                static_cast<unsigned long long>(did.other), full.texels.size(), static_cast<unsigned long long>(both.other), both.worst,
                static_cast<unsigned long long>(self.other));
    std::fflush(stdout);
    drawn += did.other != 0;
    expect(!full.texels.empty() && full.texels.size() == lean.texels.size() && !self.other && !both.other, what + ": the same picture");
    expect(r.lens[4].texels.size() == lean.texels.size() && !beside.other,
           what + ": the same picture drawn into another image");
  }
  expect(drawn, "the leaner lens: the lens is drawn in some case");
}

// The lying snow in half of the pixels (BF_FEATURES_HALF_SNOW, off): those that it draws are the whole pass's but for a
// thousandth of them, at edges, where it finds the way a surface faces by another look (HALF_SNOW_OUT). The others, worked
// out from their neighbours, are off by as much as this prints. With --pictures both stand in the folder.
// With `haze` it is the haze that is drawn in half of them, and laid over the picture by a pass of its own (haze_half).
void half_the_snow(OurHost& host, Pictures& pictures, OurOptions options, const std::string& only, const std::string& pictures_to, bool haze = false) {
  options.full = options.still = false, options.wait = options.kept = true, options.frames = 0;
  std::vector<Case> all;
  for (Case c : cases())
    if (among(haze ? "snow,blizzard,day,dawn,sea,dusk,storm,rain_cover,rain_day,wet_ground,fog,lamps,cockpit,grass" : "snow,blizzard", c.name)) all.push_back(c);
  for (const auto& [name, camera] : {std::pair{"snow_under_slab", 2}, {"snow_houses", 13}, {"snow_slab", 14}}) {
    Case c = *std::find_if(all.begin(), all.end(), [](const Case& of) { return !std::strcmp(of.name, "snow"); });
    c.name = name, c.camera = camera, all.push_back(c);
  }
  // (On a clear day the haze is drawn whole, so the sea's mirror in half of the pixels needs some ground fog.)
  if (haze) {
    Case c = *std::find_if(all.begin(), all.end(), [](const Case& of) { return !std::strcmp(of.name, "sea"); });
    c.name = "sea_fog", c.ground_fog = 0.3f, all.push_back(c);
  }
  for (const Case& c : all) {
    if (!only.empty() && !among(only, c.name)) continue;
    OurResult with[3];  // whole, half, whole once more
    for (int i = -1; i < 3; ++i) {
      ours::only.half_snow = i == 1 || haze, ours::only.half_haze = i == 1 && haze;
      OurResult r = run(host, pictures, c, options);
      if (i >= 0) with[i] = std::move(r);
    }
    ours::only.half_snow = ours::only.half_haze = false;
    const std::string what = std::string(haze ? "the haze in half of the pixels: " : "the snow in half of the pixels: ") + c.name;
    const Field &a = with[0].after[kFog], &b = with[1].after[kFog], &self = with[2].after[kFog];
    if (!with[0].ok || !with[1].ok || !with[2].ok || a.texels.size() != size_t(options.width) * options.height * 4 || a.texels.size() != b.texels.size()) {
      expect(false, what + ": the sky draws");
      continue;
    }
    uint64_t other[2]{}, seen[2]{}, selves = 0;
    double sum = 0.0;
    for (size_t i = 0; i < a.texels.size(); ++i) {
      const size_t pixel = i / 4, x = pixel % options.width, y = pixel / options.width, filled = (x ^ y) & 1;
      const float d = std::fabs(a.texels[i] - b.texels[i]);
      other[filled] += d >= 0.004f, seen[filled] += d >= 0.04f, selves += std::fabs(a.texels[i] - self.texels[i]) >= 0.004f;
      if (filled) sum += d;
    }
    const double of = double(a.texels.size()) / 2.0;
    std::printf("%-52s drawn: %llu off by 0.004 or more, %llu by 0.04 (by itself, all: %llu); worked out: %.2f%% by 0.004 or more, %.2f%% by 0.04, %.5f in the mean\n",
                what.c_str(), static_cast<unsigned long long>(other[0]), static_cast<unsigned long long>(seen[0]), static_cast<unsigned long long>(selves), 100.0 * double(other[1]) / of,
                100.0 * double(seen[1]) / of, sum / of);
    std::fflush(stdout);
    // (The half haze starts its marches at another grain, so there a drawn pixel is the whole pass's but for that grain.)
    expect(double(haze ? seen[0] : other[0]) < of * (haze ? 0.01 : 0.002) + 2.0 * double(selves), what + ": what is drawn is the whole pass's, but at edges");
    // Seen from a little further off, three by three pixels together: dots may lie elsewhere there, stripes may not be.
    if (haze) {
      const auto shown = [](float v) { return std::pow(std::clamp(double(v), 0.0, 1.0), 1.0 / 2.2); };
      uint64_t apart = 0;
      double most = 0.0;
      const size_t w = size_t(options.width), h = size_t(options.height);
      for (size_t y = 1; y + 1 < h; ++y)
        for (size_t x = 1; x + 1 < w; ++x) {
          double by = 0.0;
          for (size_t k = 0; k < 9; ++k) {
            const size_t i = ((y + k / 3 - 1) * w + x + k % 3 - 1) * 4 + 1;
            by += shown(b.texels[i]) - shown(a.texels[i]);
          }
          by = std::fabs(by) / 9.0, apart += by > 0.012, most = std::max(most, by);
        }
      // (Stripes in a thin wisp of fog, before the grain was mended: 0.035% of `fog`, 0.071% of `sea_fog`. Rain has thin edges, 0.55%.)
      expect(double(apart) / double(w * h) < (!std::strcmp(c.name, "fog") ? 0.0002 : !std::strcmp(c.name, "sea_fog") ? 0.0005 : 0.0075), what + ": no stripes");
      std::printf("%-52s three by three: %.3f%% off by 3 levels or more, %.1f levels at the most\n", what.c_str(), 100.0 * double(apart) / double(w * h), most * 255.0);
      std::fflush(stdout);
    }
    if (!pictures_to.empty()) {
      bf::render::weather::test::Picture one{uint32_t(options.width), uint32_t(options.height), a.texels};
      write_ppm(pictures_to + "/" + c.name + "_whole.ppm", one, 1.0f, true);
      one.texels = b.texels, write_ppm(pictures_to + "/" + c.name + "_half.ppm", one, 1.0f, true);
    }
  }
}

// The fog on what the sea mirrors (BF_FEATURES_SEA_MIRROR_FOG): without fog the picture is the original's to the bit, with
// it only what the reflected ray found of the world changes (the renderer's debug view 8 says where), and nothing of the
// mirrored sky. The whole pass and its variant draw the same.
void the_sea_mirrors_fog(OurHost& host, Pictures& pictures, OurOptions options, const std::string& only, const std::string& pictures_to) {
  options.wait = options.kept = true, options.frames = 0;
  struct Kind {
    const char *name, *from;
    float fog;
    bool none;
  };
  for (const Kind& kind : {Kind{"no fog", "sea", 0.0f, true}, {"a clear day's 9%", "sea", 0.09f, false}, {"half the fog", "sea", 0.5f, false},
                           {"a night", "aurora_sea", 0.3f, false}, {"a storm", "storm", -1.0f, false}, {"a blizzard", "blizzard", -1.0f, false}}) {
    if (!only.empty() && !among(only, kind.from)) continue;
    Case c;
    for (const Case& of : cases())
      if (!std::strcmp(of.name, kind.from)) c = of;
    c.reflection = true, c.camera = 6;
    if (kind.fog >= 0.0f) c.fog = kind.fog;
    enum { kOff, kOn, kOffAgain, kWhole, kFound, kRuns };
    Field seen[kRuns];
    bool ok = true;
    for (int i = -1; i < kRuns; ++i) {  // (the first one makes the variants)
      ours::only.inputs = [i](s::Sky::Inputs& in) {
        in.sea_mirror_fog = i == kOn || i == kWhole;
        if (i == kFound) in.debug = 8;
      };
      options.full = i == kWhole;
      OurResult r = run(host, pictures, c, options);
      ok &= r.ok;
      if (i >= 0) seen[i] = std::move(r.after[kFog]);
    }
    const std::string what = std::string("the fog on what the sea mirrors: ") + kind.name;
    const size_t numbers = size_t(options.width) * options.height * 4;
    for (const Field& f : seen) ok &= f.texels.size() == numbers;
    if (!ok) {
      expect(false, what + ": the sky draws");
      continue;
    }
    uint64_t found = 0, changed = 0, plain = 0, elsewhere = 0;
    double before = 0.0, after = 0.0, most = 0.0;
    for (size_t i = 0; i < numbers; i += 4) {
      const bool here = seen[kFound].texels[i + 2] > 0.0f;
      double by = 0.0;
      for (size_t k = i; k < i + 3; ++k) by = std::max(by, std::fabs(double(seen[kOn].texels[k]) - seen[kOff].texels[k]));
      found += here, changed += by > 0.0, plain += by >= 0.004, elsewhere += by > 0.0 && !here, most = std::max(most, by);
      if (here) before += seen[kOff].texels[i + 1], after += seen[kOn].texels[i + 1];
    }
    const Apart self = apart(seen[kOff], seen[kOffAgain]), whole = apart(seen[kOn], seen[kWhole]);
    std::printf("%-54s found in %llu pixels, %llu changed (%llu by 0.004 or more, %.4f at the most), %llu of them elsewhere; green there %.4f, "
                "now %.4f; by itself %llu numbers, the whole pass %llu (%llu by 0.004)\n",
                what.c_str(), static_cast<unsigned long long>(found), static_cast<unsigned long long>(changed), static_cast<unsigned long long>(plain),
                most, static_cast<unsigned long long>(elsewhere), before / double(std::max<uint64_t>(found, 1)),
                after / double(std::max<uint64_t>(found, 1)), static_cast<unsigned long long>(self.other),
                static_cast<unsigned long long>(whole.other), static_cast<unsigned long long>(whole.seen));
    std::fflush(stdout);
    expect(found > 1000, what + ": the sea mirrors something");
    expect(kind.none ? !changed : changed > 0, what + (kind.none ? ": the same picture to the bit" : ": it is seen"));
    // (A storm and a blizzard do not repeat themselves to the bit: 9,000 to 16,000 and some 50 numbers from run to run. What
    // changes elsewhere is held against that scatter; a scene that repeats itself has none.)
    expect(elsewhere <= (self.other ? self.other * 3 + 100 : 0), what + ": only what was found changes");
    expect(whole.seen * 1000 < numbers, what + ": the whole pass draws it too");
    if (pictures_to.empty()) continue;
    std::string file = kind.name;
    std::replace_if(file.begin(), file.end(), [](char l) { return !std::isalnum(static_cast<unsigned char>(l)); }, '_');
    for (const auto& [i, name] : {std::pair{kOff, "before"}, {kOn, "after"}})
      write_ppm(pictures_to + "/" + file + "_" + name + ".ppm", {uint32_t(options.width), uint32_t(options.height), seen[i].texels}, 1.0f, true);
  }
}

// Our sea (BF_FEATURES_SEA_CALM): it changes the sea and nothing else, every number stays one, and the whole pass and its
// variant draw the same. So does the sea that goes on to the horizon (BF_FEATURES_SEA_FAR). Where the mask says what lies over
// the sea (BF_FEATURES_SEA_SMOKE), thick smoke hides the mirror as it does without.
void the_calm_sea(OurHost& host, Pictures& pictures, OurOptions options, const std::string& only) {
  options.wait = options.kept = true, options.frames = 0;
  for (const char* from : {"aurora_sea", "storm", "sea"}) {  // (the plain one last: the sky keeps an aurora)
    if (!only.empty() && !among(only, from)) continue;
    Case c;
    for (const Case& of : cases())
      if (!std::strcmp(of.name, from)) c = of;
    c.reflection = c.sea_ends = true, c.camera = 6;
    enum { kOff, kOn, kOffAgain, kWhole, kStrength, kCovered, kFar, kFarWhole, kFarStrength, kRuns };
    Field seen[kRuns];
    bool ok = true;
    for (int i = -1; i < kRuns; ++i) {  // (the first one makes the variants)
      ours::only.sea_covered = i == kCovered;
      ours::only.inputs = [i](s::Sky::Inputs& in) {
        in.sea_far = i >= kFar;
        in.sea_calm = i == kOn || i == kWhole || i == kCovered || in.sea_far;
        if (i == kStrength || i == kFarStrength) in.debug = 12;  // (how strong the sea mirrors, 0 off the sea)
      };
      options.full = i == kWhole || i == kFarWhole;
      OurResult r = run(host, pictures, c, options);
      ok &= r.ok;
      if (i >= 0) seen[i] = std::move(r.after[kFog]);
    }
    ours::only.sea_covered = false;
    const std::string what = std::string("our sea, ") + from;
    const size_t numbers = size_t(options.width) * options.height * 4;
    for (const Field& f : seen) ok &= f.texels.size() == numbers;
    if (!ok) {
      expect(false, what + ": the sky draws");
      continue;
    }
    uint64_t sea = 0, changed = 0, elsewhere = 0, broken = 0;
    for (size_t i = 0; i < numbers; i += 4) {
      const bool here = seen[kStrength].texels[i] > 0.0f || seen[kStrength].texels[i + 1] > 0.0f;
      double by = 0.0;
      for (size_t k = i; k < i + 3; ++k) {
        by = std::max(by, std::fabs(double(seen[kOn].texels[k]) - seen[kOff].texels[k]));
        broken += !std::isfinite(seen[kOn].texels[k]);
      }
      sea += here, changed += by > 0.002, elsewhere += by > 0.002 && !here;
    }
    const Apart self = apart(seen[kOff], seen[kOffAgain]), whole = apart(seen[kOn], seen[kWhole]);
    std::printf("%-54s sea in %llu pixels, %llu changed, %llu of them elsewhere; by itself %llu numbers, the whole pass %llu by 0.004\n",
                what.c_str(), static_cast<unsigned long long>(sea), static_cast<unsigned long long>(changed),
                static_cast<unsigned long long>(elsewhere), static_cast<unsigned long long>(self.other), static_cast<unsigned long long>(whole.seen));
    std::fflush(stdout);
    expect(sea > 1000 && changed > 100, what + ": it is seen");
    expect(!broken, what + ": every number is one");
    expect(elsewhere * 200 < numbers / 4, what + ": hardly anything but the sea changes");
    expect(whole.seen * 1000 < numbers, what + ": the whole pass draws it too");
    uint64_t farther = 0, far_changed = 0, far_elsewhere = 0, far_broken = 0;
    for (size_t i = 0; i < numbers; i += 4) {
      const auto strong = [&](int run) { return seen[run].texels[i] > 0.0f || seen[run].texels[i + 1] > 0.0f; };
      double by = 0.0;
      for (size_t k = i; k < i + 3; ++k) {
        by = std::max(by, std::fabs(double(seen[kFar].texels[k]) - seen[kOn].texels[k]));
        far_broken += !std::isfinite(seen[kFar].texels[k]);
      }
      farther += strong(kFarStrength) && !strong(kStrength);
      far_changed += by > 0.002, far_elsewhere += by > 0.002 && !strong(kFarStrength) && !strong(kStrength);
    }
    const Apart covered = apart(seen[kOn], seen[kCovered]), far_whole = apart(seen[kFar], seen[kFarWhole]);
    std::printf("%-54s %llu pixels more, %llu changed, %llu of them elsewhere; the whole pass %llu by 0.004, covered %llu\n",
                (what + ", to the horizon").c_str(), static_cast<unsigned long long>(farther), static_cast<unsigned long long>(far_changed),
                static_cast<unsigned long long>(far_elsewhere), static_cast<unsigned long long>(far_whole.seen),
                static_cast<unsigned long long>(covered.seen));
    std::fflush(stdout);
    expect(farther > 100, what + ": it goes on to the horizon");
    expect(!far_broken, what + ": every number is one out there");
    expect(far_elsewhere * 200 < numbers / 4, what + ": hardly anything but the sea changes out there");
    expect(far_whole.seen * 1000 < numbers, what + ": the whole pass draws it out there too");
    expect(covered.seen * 1000 < numbers, what + ": the mask hides the mirror under thick smoke as the picture did");
  }
  ours::only.inputs = nullptr;
}

// The falling weather with a program for each kind against the original's one program, in the scenes with a world: drops that
// land, splash, run off and drip. Both pools live through the whole case, and its last picture is looked at.
void the_fall_by_kind(OurHost& host, Pictures& pictures, OurOptions options, const std::string& only) {
  uint64_t changed = 0;
  for (const Case& c : cases()) {
    if (!c.falling || (!only.empty() && !among(only, c.name))) continue;
    ours::Only::Kinds kinds;
    ours::only.kinds = &kinds, ours::only.device = host.device;
    const OurResult drawn = run(host, pictures, c, options);
    ours::only.kinds = nullptr;
    const std::string what = std::string("the falling weather by kind, ") + c.name;
    Field seen[3];
    for (int i = 0; i < 3; ++i)
      if (!drawn.ok || !kinds.drawn || !kinds.picture[i] || !host.read(kinds.picture[i], seen[i])) return expect(false, what + ": its picture");
    uint64_t falls = 0, other = 0;
    float worst = 0.0f;
    for (size_t i = 0; i < seen[0].texels.size(); ++i) {
      falls += seen[0].texels[i] != seen[1].texels[i];
      if (!std::memcmp(&seen[1].texels[i], &seen[2].texels[i], sizeof(float))) continue;
      ++other, worst = std::max(worst, std::fabs(seen[1].texels[i] - seen[2].texels[i]));
    }
    std::printf("%-54s %8llu numbers changed by it, %llu differ by at most %g, %d kinds\n", what.c_str(),
                static_cast<unsigned long long>(falls), static_cast<unsigned long long>(other), worst, kinds.most);
    expect(!other, what + ": the same picture to the bit");
    changed += falls;
  }
  expect(changed > 1000, "the falling weather by kind: something falls in some case");
}

// Kinds of falling weather that can show nothing are neither moved nor drawn (WeatherParticles::Look). Two pools are given
// the same weather, one that leaves out and one that does not, and each frame looked at is the same to the bit. No world is
// round the eye here, so what lands and drips is not in it: the pictures beside the original's have that.
void the_fall_leaner(Gpu& gpu, OurHost& host) {
  constexpr uint32_t kWidth = 640, kHeight = 360;
  const auto plain = [&](uint32_t w, uint32_t h, g::TEXTURE_FORMAT format, bool target, const void* texels, uint32_t stride) {
    g::TextureDesc d;
    d.Name = "falling, a test's", d.Type = g::RESOURCE_DIM_TEX_2D, d.Width = w, d.Height = h, d.Format = format;
    d.Usage = texels ? g::USAGE_IMMUTABLE : g::USAGE_DEFAULT, d.BindFlags = g::BIND_SHADER_RESOURCE;
    if (target) d.BindFlags |= g::BIND_RENDER_TARGET;
    g::TextureSubResData bytes{texels, stride};
    g::TextureData data(&bytes, 1);
    g::RefCntAutoPtr<g::ITexture> made;
    host.device->CreateTexture(d, texels ? &data : nullptr, &made);
    return made;
  };
  const float sky_depth = 0.0f, grey[4] = {0.2f, 0.25f, 0.3f, 1.0f};
  const auto depth = plain(1, 1, g::TEX_FORMAT_R32_FLOAT, false, &sky_depth, 4);
  const auto behind = plain(1, 1, g::TEX_FORMAT_RGBA32_FLOAT, false, grey, 16);
  enum Way { kAll, kLean, kByKind, kAsInTheGame, kWays };  // (the last one does not wait for the kinds' programs)
  g::RefCntAutoPtr<g::ITexture> picture[kWays];
  s::WeatherParticles pool[kWays];
  for (int i = 0; i < kWays; ++i) {
    picture[i] = plain(kWidth, kHeight, g::TEX_FORMAT_RGBA16_FLOAT, true, nullptr, 0);
    if (!picture[i] || !depth || !behind || !pool[i].Load(host.device, 1u << 18, 1u << 12))
      return expect(false, "the leaner falling weather: its pool");
    pool[i].DoAll(i == kAll);
    pool[i].ByKind(i >= kByKind, i == kByKind);
  }
  // Seconds of the weather, how much of it, and how long a frame is in it. Longer than a minute of rest is in it.
  struct Part {
    const char* name;
    float rain, snow, wet, step;
    int frames;
  };
  constexpr Part kParts[] = {{"dry and wet ground", 0.0f, 0.0f, 0.6f, 0.05f, 20},
                             {"rain", 1.0f, 0.0f, 1.0f, 0.03f, 60},
                             {"snow", 0.0f, 0.7f, 0.2f, 0.03f, 60},
                             {"a long rest", 0.0f, 0.0f, 0.3f, 0.5f, 160},
                             {"rain again", 0.4f, 0.0f, 1.0f, 0.03f, 40},
                             {"a blizzard", 0.0f, 1.0f, 0.0f, 0.03f, 40},
                             {"a drizzle", 0.15f, 0.0f, 0.7f, 0.011f, 120},
                             {"wet ground", 0.0f, 0.0f, 1.0f, 0.07f, 60}};
  float carries[16] = {};
  double now = 100.0;
  uint64_t dispatches[kWays] = {}, draws[kWays] = {}, looked = 0, other[kWays] = {}, other_slots[kWays] = {},
           living = 0;
  uint64_t moved[kWays] = {}, shown[kWays] = {};
  // What the pool's slots hold, all of them.
  g::RefCntAutoPtr<g::IBuffer> copied;
  const auto slots_of = [&](const s::WeatherParticles& from, std::vector<float>& out) {
    g::BufferDesc d = from.Slots()->GetDesc();
    out.resize(size_t(d.Size / 4));
    d.Name = "the slots read back", d.Usage = g::USAGE_STAGING, d.CPUAccessFlags = g::CPU_ACCESS_READ,
    d.BindFlags = g::BIND_NONE, d.Mode = g::BUFFER_MODE_UNDEFINED;
    if (!copied) host.device->CreateBuffer(d, nullptr, &copied);
    if (!copied) return false;
    const auto copy = [&](g::IDeviceContext& context) {
      context.CopyBuffer(from.Slots(), 0, kMove, copied, 0, d.Size, kMove);
    };
    if (!host.frame(copy)) return false;
    bool read = false;
    host.frame([&](g::IDeviceContext& context) {
      void* data = nullptr;
      context.MapBuffer(copied, g::MAP_READ, g::MAP_FLAG_DO_NOT_WAIT, data);
      if (!data) return;
      std::memcpy(out.data(), data, size_t(d.Size));
      context.UnmapBuffer(copied, g::MAP_READ);
      read = true;
    });
    return read;
  };
  std::vector<float> slots[2];
  int kinds = 0, kinds_in_time = 0;
  for (const Part& part : kParts) {
    uint64_t lit = 0;
    for (int f = 0; f < part.frames; ++f, now += part.step) {
      s::ParticleWeather weather;
      weather.known = true, weather.rain = part.rain, weather.snow = part.snow, weather.wet = part.wet;
      weather.wind_way[0] = 0.8f, weather.wind_way[1] = 0.6f, weather.wind_speed = 7.0f;
      weather.ground_known = true, weather.eye_above_ground = 1.7f;
      const auto e = s::particle_emitters(weather, now, s::ParticleSettings());
      s::WeatherParticles::Emitter emitters[16];
      s::WeatherParticles::Inputs in;
      int count = std::min(e.count, 13);  // (all of them want more than the pool has)
      for (int k = 0; k < count; ++k) {
        std::memcpy(emitters[k].numbers, e.numbers[k], sizeof(e.numbers[k]));
        emitters[k].slots = e.slots[k];
        in.spawn[k] = k >= 2 ? ws_spawn_count(e.rates[k], part.step, &carries[k]) : 0;
      }
      // One more, whose pieces are born in a box round the eye, live for some seconds, and come in the rain alone.
      auto& own = emitters[count];
      own = emitters[2], own.slots = 900;
      own.numbers[0][0] = 2.0f, own.numbers[0][1] = 3.0f, own.numbers[1][0] = own.numbers[1][1] = 0.1f;
      own.numbers[7][0] = 0.0f, own.numbers[7][1] = 6.0f, own.numbers[7][2] = 4.0f, own.numbers[7][3] = 2.0f;
      own.numbers[8][2] = 0.0f;
      own.numbers[2][0] = own.numbers[2][1] = 0.3f, own.numbers[2][2] = own.numbers[2][3] = 0.0f;  // nearly still
      own.numbers[3][0] = own.numbers[3][1] = own.numbers[3][2] = 0.0f;
      in.spawn[count++] = part.rain > 0.0f ? 7 : 0;
      in.eye[0] = float(1.0 * now), in.eye[1] = 12.0f, in.eye[2] = float(-0.5 * now);
      const float x = 1.0f, y = -x * kWidth / kHeight;  // what the eye sees: along the third axis
      const float rows[4][4] = {{x, 0, 0, 0}, {0, y, 0, 0}, {0, 0, 0.5f, 1.0f},
                                {-x * in.eye[0], -y * in.eye[1], -0.5f * in.eye[2], -in.eye[2]}};
      std::memcpy(in.view_proj, rows, sizeof(rows));
      in.width = kWidth, in.height = kHeight, in.seconds = now, in.dt = part.step;
      in.depth = depth->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE);
      in.scene = behind->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE);
      in.world.weather[0] = weather.rain, in.world.weather[1] = weather.snow, in.world.weather[2] = weather.wet;
      in.world.weather[3] = e.gust, in.world.drift[0] = e.drift[0], in.world.drift[2] = e.drift[1];
      in.world.drift[3] = e.wind_speed;
      for (int k = 0; k < 3; ++k) in.sun_color[k] = 0.5f, in.ambient[k] = 0.4f, in.snow_fog[k] = 0.6f;
      in.projected_streaks = in.sprite_cells = in.clear_water = in.clear_unbent = in.crown_up = true;
      in.snow_measured = in.snow_look = in.snow_lit = in.snow_one_look = in.snow_dense = true;
      in.snow_flake_measured = in.snow_count = true;
      bool drawn = true;
      // A match that ends while the kinds' programs are being made: the game gives its pool another's things then.
      if (part.rain > 0.0f && f < 4) {
        s::WeatherParticles gone;
        gone.ByKind(true);
        const bool made = gone.Load(host.device, 1u << 18, 1u << 12);
        in.target = picture[kAll]->GetDefaultView(g::TEXTURE_VIEW_RENDER_TARGET);  // (it is cleared below)
        host.frame([&](g::IDeviceContext& context) {
          gone.SetEmitters(emitters, count);
          drawn = made && gone.Apply(&context, in);
        });
        gone = s::WeatherParticles();
        if (!drawn) return expect(false, "the falling weather by kind: a pool that goes");
      }
      for (int i = 0; i < kWays; ++i) {
        const auto before = gpu.gfx.stats;
        in.target = picture[i]->GetDefaultView(g::TEXTURE_VIEW_RENDER_TARGET);
        host.frame([&](g::IDeviceContext& context) {
          context.ClearRenderTarget(in.target, grey, kMove);
          pool[i].SetEmitters(emitters, count);
          drawn = pool[i].Apply(&context, in) && drawn;
        });
        dispatches[i] += gpu.gfx.stats.dispatches - before.dispatches, draws[i] += gpu.gfx.stats.draws - before.draws;
        moved[i] += pool[i].SlotsMoved(), shown[i] += pool[i].SlotsDrawn();
      }
      if (!drawn) return expect(false, "the leaner falling weather: it draws");
      if (pool[kAll].KindsDrawn() || pool[kLean].KindsDrawn()) return expect(false, "the leaner falling weather: the whole program alone");
      kinds = std::max(kinds, pool[kByKind].KindsDrawn()), kinds_in_time = std::max(kinds_in_time, pool[kAsInTheGame].KindsDrawn());
      if (f % 5 && f + 1 < part.frames) continue;
      Field seen[kWays];
      for (int i = 0; i < kWays; ++i)
        if (!host.read(picture[i], seen[i])) return expect(false, "the leaner falling weather: its picture");
      ++looked;
      for (int w = 0; w < kWays; ++w) {
        if (!slots_of(pool[w], slots[w != 0])) return expect(false, "the leaner falling weather: its slots");
        for (size_t i = 0; w && i < slots[0].size(); ++i)
          other_slots[w] += std::memcmp(&slots[0][i], &slots[1][i], sizeof(float)) != 0;
        for (size_t i = 7; !w && i < slots[0].size(); i += 16) living += slots[0][i] > 0.0f;
      }
      for (size_t i = 0; i < seen[0].texels.size(); ++i) {
        for (int w = kLean; w < kWays; ++w) other[w] += std::memcmp(&seen[kAll].texels[i], &seen[w].texels[i], sizeof(float)) != 0;
        lit += seen[kAll].texels[i] != seen[kAll].texels[i % 4];
      }
    }
    std::printf("the leaner falling weather, %-20s %llu numbers of its pictures are not the first pixel's\n", part.name,
                static_cast<unsigned long long>(lit));
    const bool falls = part.rain > 0.0f || part.snow > 0.0f;
    expect(!falls || lit > 1000, std::string("the leaner falling weather: something falls in ") + part.name);
  }
  const auto n = [](uint64_t number) { return static_cast<unsigned long long>(number); };
  std::printf("the leaner falling weather: %llu pictures, %llu numbers differ, with a program for each kind %llu and %llu, %d and %d kinds at most\n",
              n(looked), n(other[kLean]), n(other[kByKind]), n(other[kAsInTheGame]), kinds, kinds_in_time);
  std::printf("the leaner falling weather: %llu, %llu and %llu dispatches, %llu, %llu and %llu draws\n", n(dispatches[kAll]),
              n(dispatches[kLean]), n(dispatches[kByKind]), n(draws[kAll]), n(draws[kLean]), n(draws[kByKind]));
  std::printf(
      "the leaner falling weather: %llu slots lived in those pictures, %llu, %llu and %llu numbers of the slots "
      "differ\n",
      n(living), n(other_slots[kLean]), n(other_slots[kByKind]), n(other_slots[kAsInTheGame]));
  std::printf("the leaner falling weather: %.0f slots a frame moved in place of %.0f, %.0f drawn in place of %.0f\n",
              double(moved[kLean]) / double(draws[kAll]), double(moved[kAll]) / double(draws[kAll]),
              double(shown[kLean]) / double(draws[kAll]), double(shown[kAll]) / double(draws[kAll]));
  expect(living > 0 && !other_slots[kLean] && !other_slots[kByKind] && !other_slots[kAsInTheGame],
         "the leaner falling weather: the same slots to the bit");
  expect(!other[kLean], "the leaner falling weather: the same pictures to the bit");
  expect(!other[kByKind] && !other[kAsInTheGame], "the falling weather by kind: the same pictures to the bit");
  expect(kinds >= 6 && kinds_in_time > 0, "the falling weather by kind: the kinds have programs of their own");
  expect(draws[kLean] != draws[kAll], "the leaner falling weather: it leaves something out");
}

// A program whose sums and products are rounded one by one: no driver may make one of two (NoContraction).
void strict(std::vector<uint32_t>& words) {
  std::vector<uint32_t> marks;
  size_t types = 0;  // where the first type stands, behind all the other marks
  for (size_t i = 5; i < words.size() && words[i] >> 16; i += words[i] >> 16) {
    const uint32_t op = words[i] & 0xffff;
    if (!types && op >= 19 && op <= 39) types = i;
    const bool sum = op == 127 || op == 129 || op == 131 || op == 133 || op == 136 || (op >= 142 && op <= 148);
    if (sum) marks.insert(marks.end(), {3u << 16 | 71u, words[i + 2], 42u});
  }
  words.insert(words.begin() + std::ptrdiff_t(types), marks.begin(), marks.end());
}

// The air's volume (Sky::DrawFroxels) with two numbers a cell against the original's four, and the glow (Sky::DrawGlow) with
// its largest level drawn where it is read: the haze that reads both must be the same picture. To the bit when every sum is
// rounded by itself, but for a few numbers in a world: exp, mix and the like are not sums, and a compiler takes them apart
// in its own way in each program. As the programs are in the game none may be far enough apart to be seen. A storm's clouds
// are never the same twice (see the_air_leaner): there the original's own second picture says how much that is.
void the_volume_leaner(Gpu& gpu, OurHost& host, Pictures& pictures, OurOptions options, const std::string& only) {
  options.full = options.still = false, options.wait = options.lean = true, options.frames = 0;
  int drawn = 0;
  for (const Case& c : cases()) {
    if (c.changing || (!only.empty() && !among(only, c.name))) continue;
    const std::string what = std::string("the leaner volume of the air: ") + c.name;
    for (const bool strictly : {true, false}) {
      OurResult with[3];
      if (strictly) gpu.gfx.on_program = strict;
      // (Once before: the light that the clouds leave to the world goes on from the case before.)
      for (int i = -1; i < 3; ++i) {
        s::only.inputs = [i](s::Sky::Inputs& in) { in.air_lean = i == 1; };
        OurResult r = run(host, pictures, c, options);
        if (i >= 0) with[i] = std::move(r);
      }
      s::only.inputs = nullptr;
      gpu.gfx.on_program = nullptr;
      if (!with[0].ok || !with[1].ok || !with[2].ok) return expect(false, what + ": the sky draws");
      const Field &a = with[0].after[kFog], &b = with[1].after[kFog];
      const Apart both = apart(a, b), self = apart(a, with[2].after[kFog]);
      std::printf("%-56s %-10s %8llu of %zu numbers differ, by %.6f at the most; by itself %llu, %.6f\n", what.c_str(),
                  strictly ? "strictly" : "as it is", static_cast<unsigned long long>(both.other), a.texels.size(), both.worst,
                  static_cast<unsigned long long>(self.other), self.worst);
      std::fflush(stdout);
      ++drawn;
      // Where the original's own second picture is another one, a ten thousandth of the numbers may be seen, and twice its own.
      const bool moves = self.other != 0;
      const bool close = both.seen * 10000 <= (moves ? a.texels.size() + 20000 * self.seen : 0);
      expect(!a.texels.empty() && a.texels.size() == b.texels.size() && close && (!strictly || both.other <= 20 || moves),
             what + ": the same picture");
    }
  }
  expect(drawn, "the leaner volume of the air: some case has a haze");
}

// The clouds' shadow map made by the clock and in even shares (Sky::Inputs::cloud_shadow_even) against all of it in every
// third frame: 60 frames a second while the clouds drift. No picture may tell which way it was. And how many rows a frame
// makes: an even share at every frame rate, never more than a third, and all of it where the hour or the weather jumps.
bool shadow_slow = false;  // (--shadow-slow: with Sky::Inputs::cloud_shadow_slow)
void the_shadow_evenly(OurHost& host, Pictures& pictures, OurOptions options, const std::string& only) {
  options.wait = options.lean = true, options.full = options.still = false, options.timed = 1;
  int looked = 0;
  std::vector<uint32_t> shares;
  s::only.after_sky = [&](const bf::render::weather::Sky& sky) { shares.push_back(sky.cloud_shadow_share()); };
  for (Case c : cases()) {
    if (c.changing || c.small_until || c.round_at || (only.empty() ? !among(shadow_slow ? "day,noon_broken,storm,rain_day,dusk,snow,sea,low_night,low_night_storm" : "day,noon_broken,storm,rain_day,dusk,snow,sea", c.name) : !among(only, c.name))) continue;
    c.still = true;
    // (By night the slow way makes it once a second, for the sky's cube alone.)
    const bool night = among("low_night,low_night_storm", c.name);
    options.frames = night ? 288 : 144, options.kept = night;
    const auto draw = [&](bool even, double rate) {
      shares.clear();
      int frame = 0;
      s::only.inputs = [=](s::Sky::Inputs& in) mutable { in.cloud_shadow_even = even, in.cloud_shadow_slow = shadow_slow, in.clear_sky = false, in.cloud_shadow_clock = double(frame++) / rate; };
      OurResult r = run(host, pictures, c, options);
      s::only.inputs = nullptr;
      return r;
    };
    draw(false, 60.0);  // (the light that the clouds leave to the world goes on from the case before)
    const OurResult one = draw(false, 60.0), self = draw(false, 60.0);
    const std::string what = std::string("the clouds' shadow map, evenly: ") + c.name;
    for (const double rate : {60.0, 30.0, 144.0}) {
      if (c.rate < 60 && rate > 30.0) continue;  // (a flight of 20 steps a second: with a faster clock for the map it would be three to seven times as fast)
      const OurResult two = draw(true, rate);
      if (!one.ok || !two.ok || !self.ok || std::find(shares.begin(), shares.end(), 512u) == shares.end()) return expect(false, what + ": the sky draws");
      // (The first one is whole, and comes when the clouds' noise is there.)
      const std::vector<uint32_t> steady(std::find(shares.begin(), shares.end(), 512u) + 1, shares.end());
      uint32_t most = 0, sum = 0;
      for (const uint32_t each : steady) most = std::max(most, each), sum += each;
      if (night) {
        const Apart cubes = apart(one.cube, two.cube), own = apart(one.cube, self.cube);
        std::printf("%-46s at %3.0f frames: of the cube %llu of %zu numbers differ, by %.6f at the most; by itself %llu, %.6f\n", what.c_str(), rate,
                    static_cast<unsigned long long>(cubes.other), one.cube.texels.size(), cubes.worst, static_cast<unsigned long long>(own.other), own.worst);
        expect(!one.cube.texels.empty() && cubes.seen * 1000 <= one.cube.texels.size() + 2000 * own.seen, what + ": the same cube");
        expect(!shadow_slow || double(sum) / double(steady.size()) < 1024.0 / rate + 8.0, what + ": once a second");
      }
      const Field &a = one.after[kFog], &b = two.after[kFog];
      const Apart both = apart(a, b), by_itself = apart(a, self.after[kFog]);
      std::printf("%-46s at %3.0f frames: %4.0f rows a frame, %u at the most, in %zu frames; %llu of %zu numbers differ, %llu by 0.004 or more, by %.6f at the most; "
                  "by itself %llu, %llu, %.6f\n",
                  what.c_str(), rate, double(sum) / double(steady.size()), most, steady.size(), static_cast<unsigned long long>(both.other), a.texels.size(),
                  static_cast<unsigned long long>(both.seen), both.worst, static_cast<unsigned long long>(by_itself.other),
                  static_cast<unsigned long long>(by_itself.seen), by_itself.worst);
      std::fflush(stdout);
      expect(steady.size() >= 24 && sum && most <= 176 && double(sum) / double(steady.size()) < 5120.0 / rate + 16.0, what + ": an even share in each frame");
      // (The slow way at 0.004 as often as the things by the clock may.)
      expect(both.seen * 10000 <= (shadow_slow ? 10 : 1) * a.texels.size() + 20000 * by_itself.seen, what + ": the same picture");
    }
    ++looked;
  }
  s::only.after_sky = nullptr;
  expect(looked || !only.empty(), "the clouds' shadow map, evenly: some case is drawn");
}

// The clouds' light store, the sky's table and what is read back at the eye, 30 times a second, against all of
// them in every frame, while the clouds drift: no picture may tell which way it was, and each is made as often as said.
bool light_slow = false;  // (--light-slow: with Sky::Inputs::cloud_light_slow)
bool storm_half = false;  // (--storm-half: the clouds' march in half of its texels a frame, against all of them)
int steps_rate = 120;     // (--rate)
bool haze_steps = false;  // (--haze-steps: with Sky::Inputs::cloud_haze_steps)
bool shafts_look = false; // (--shafts-look: likewise with Sky::Inputs::shafts_in_haze)
bool haze_look = false;   // (--haze-look: the same, looked at in whole pictures as --low-sun does)
bool low_sun = false;     // (--low-sun: with Sky::Inputs::cloud_light_lean)
void the_small_things_by_clock(OurHost& host, Pictures& pictures, OurOptions options, const std::string& only) {
  options.wait = options.lean = true, options.full = options.still = false, options.timed = 1;
  int looked = 0;
  uint64_t made = 0;
  s::only.after_sky = [&](const bf::render::weather::Sky& sky) { made = sky.light_shares(); };
  for (Case c : cases()) {
    if (c.changing || c.small_until || c.round_at || (only.empty() ? !among("day,noon_broken,storm,rain_day,dusk,snow,sea,models", c.name) : !among(only, c.name))) continue;
    c.still = true;
    const std::string what = std::string("by the clock: ") + c.name;
    // The same four seconds each time, whatever the frames, so that all of them end in one moment.
    const auto draw = [&](int rate, bool by_clock) {
      c.rate = rate, options.frames = 4 * rate;
      s::only.inputs = [=](s::Sky::Inputs& in) { in.small_by_clock = by_clock, in.cloud_light_slow = light_slow; };
      OurResult r = run(host, pictures, c, options);
      s::only.inputs = nullptr;
      return r;
    };
    draw(30, false);  // (the light that the clouds leave to the world goes on from the case before)
    // What the original shows at 30 frames a second: by the clock, nothing may be further from the original's picture at the
    // same rate than that is.
    const OurResult slow = draw(30, false);
    for (const int rate : {120, 60, 30}) {
      const OurResult one = draw(rate, false), self = draw(rate, false), two = draw(rate, true);
      if (!one.ok || !two.ok || !self.ok || !slow.ok) return expect(false, what + ": the sky draws");
      const Field &a = one.after[kFog], &b = two.after[kFog];
      const Apart both = apart(a, b), by_itself = apart(a, self.after[kFog]), at_30 = apart(a, slow.after[kFog]);
      std::printf("%-27s at %3d frames: of %d frames the light store in %llu; of %zu numbers by 0.004 or more: %llu, the most %.4f, the mean %.6f; "
                  "the original at 30 frames %llu, %.4f, %.6f; the original again %llu\n",
                  what.c_str(), rate, options.frames, static_cast<unsigned long long>(made), a.texels.size(),
                  static_cast<unsigned long long>(both.seen), both.worst, both.mean, static_cast<unsigned long long>(at_30.seen), at_30.worst, at_30.mean,
                  static_cast<unsigned long long>(by_itself.seen));
      std::fflush(stdout);
      // (The first 64 frames fill the light store.)
      const uint64_t beats = 30u * uint64_t(options.frames) / uint32_t(rate);
      expect(made <= beats + 66, what + ": the light store as often as said");
      const uint64_t may = a.texels.size() / 1000 + 2 * by_itself.seen;
      expect(rate == 30 ? both.seen <= may : both.seen <= may + at_30.seen, what + ": no further from the original than the original at 30 frames");
    }
    ++looked;
  }
  s::only.after_sky = nullptr;
  expect(looked || !only.empty(), "by the clock: some case is drawn");
}

// No looks toward a low sun in the clouds' march in heavy weather (Sky::Inputs::cloud_light_lean). Each look starts somewhere
// else in every frame, so the pictures differ by a grain that the frames blended smooth away. How much is left is looked at in
// blocks of 8 x 8 pixels as shown, beside the original's own picture eight frames later, whose grain lies elsewhere as well.
// It fades in, so nothing can jump. The cases "..._closes" have the weather and the clouds' cover where all of it is just gone.
void a_low_sun(OurHost& host, Pictures& pictures, OurOptions options, const std::string& only, const std::string& pictures_to) {
  options.wait = options.lean = true, options.full = options.still = false, options.timed = 1;
  constexpr uint32_t kBlock = 8;
  int looked = 0;
  std::vector<Case> all = cases();
  for (const auto& [of, name, weather] : {std::tuple{"noon_broken", "noon_closes", 0.95f}, {"rays", "evening_closes", 0.95f}, {"dusk", "dusk_closes", 0.94f},
                                          {"dawn", "dawn_closes", 0.94f}, {"low_night", "night_closes", 0.94f}, {"moon_full", "moon_closes", 0.94f}})
    for (const Case& c : cases())
      if (!std::strcmp(c.name, of)) all.push_back(c), all.back().name = name, all.back().weather = weather, all.back().cover = 0.89f;
  for (Case c : all) {
    const bool closes = std::strstr(c.name, "_closes");
    if (c.changing || c.small_until || c.round_at ||
        (only.empty() ? !closes && !among("day,dawn,storm,low_storm,low_night_storm,hurricane,hurricane_day,blizzard", c.name) : !among(only, c.name))) continue;
    c.still = true, c.rate = 60;
    const auto draw = [&](bool lean, int frames) {
      options.frames = frames;
      s::only.inputs = [=](s::Sky::Inputs& in) {
        in.cloud_haze_steps = lean && haze_look && !shafts_look, in.shafts_in_haze = lean && shafts_look, in.cloud_light_lean = lean && !haze_look;
        if (closes) in.weather = c.weather;
      };
      OurResult r = run(host, pictures, c, options);
      s::only.inputs = nullptr;
      return r;
    };
    const std::string what = std::string(haze_look ? "behind the haze: " : "a low sun: ") + c.name;
    draw(false, 240);  // (the light that the clouds leave to the world goes on from the case before)
    const OurResult one = draw(false, 240), self = draw(false, 240), later = draw(false, 248), two = draw(true, 240);
    if (!one.ok || !self.ok || !later.ok || !two.ok) return expect(false, what + ": the sky draws");
    const auto shown = [](float v) { return std::pow(std::clamp(double(v), 0.0, 1.0), 1.0 / 2.2); };
    const Field& a = one.after[kFog];
    struct Off {
      double most = 0.0, mean = 0.0, light = 0.0;
      uint64_t seen = 0;
    };
    const auto off = [&](const Field& b) {
      Off o;
      uint64_t n = 0;
      for (uint32_t y = 0; y + kBlock <= a.height; y += kBlock)
        for (uint32_t x = 0; x + kBlock <= a.width; x += kBlock)
          for (int k = 0; k < 3; ++k, ++n) {
            double d = 0.0;
            for (uint32_t i = 0; i < kBlock * kBlock; ++i) {
              const size_t at = (size_t(y + i / kBlock) * a.width + x + i % kBlock) * 4 + k;
              d += shown(b.texels[at]) - shown(a.texels[at]);
            }
            d /= double(kBlock * kBlock), o.light += d;
            d = std::fabs(d), o.mean += d, o.most = std::max(o.most, d), o.seen += d >= 1.0 / 255.0;
          }
      o.mean /= double(n), o.light /= double(n);
      return o;
    };
    const Off by_itself = off(self.after[kFog]), grain = off(later.after[kFog]), lean = off(two.after[kFog]);
    const Apart pixels = apart(a, two.after[kFog]), others = apart(a, later.after[kFog]);
    std::printf("%-28s blocks, in levels of 255: %.2f at the most, %.3f in the mean, %+.3f lighter, %llu by one or more; eight frames later %.2f, %.3f, %+.3f, %llu; again %.2f, %.3f; "
                "pixels by 0.004: %llu, eight frames later %llu\n",
                what.c_str(), lean.most * 255.0, lean.mean * 255.0, lean.light * 255.0, static_cast<unsigned long long>(lean.seen), grain.most * 255.0, grain.mean * 255.0, grain.light * 255.0,
                static_cast<unsigned long long>(grain.seen), by_itself.most * 255.0, by_itself.mean * 255.0, static_cast<unsigned long long>(pixels.seen), static_cast<unsigned long long>(others.seen));
    std::fflush(stdout);
    // (Held to what could be seen, not to the grain, which is larger.)
    expect(lean.most <= 2.0 / 255.0 + by_itself.most && lean.seen <= 10 + by_itself.seen && lean.mean <= 0.02 / 255.0 + by_itself.mean, what + ": the same picture");
    if (!pictures_to.empty()) {
      bf::render::weather::test::Picture one_of{uint32_t(options.width), uint32_t(options.height), a.texels};
      write_ppm(pictures_to + "/" + c.name + "_sun.ppm", one_of, 1.0f, true);
      one_of.texels = two.after[kFog].texels, write_ppm(pictures_to + "/" + c.name + "_sun_lean.ppm", one_of, 1.0f, true);
    }
    ++looked;
  }
  expect(looked || !only.empty(), "a low sun: some case is drawn");
}

// The same frame by frame at 120 frames a second, with the camera at rest and on its way: what is made in every fourth
// frame may not be seen as steps. Looked at in blocks of 8 x 8 pixels: how much the difference between the two ways
// changes from one frame to the next, beside how much the picture itself changes.
void no_steps_by_clock(OurHost& host, Pictures& pictures, OurOptions options, const std::string& only) {
  options.wait = options.lean = true, options.full = options.still = false, options.timed = 1;
  constexpr int kLooked = 32, kBlock = 8;
  struct Blocks {
    uint32_t w = 0, h = 0;
    std::vector<float> light;
  };
  int looked = 0;
  for (Case c : cases()) {
    if (c.changing || c.small_until || c.round_at || (only.empty() ? !among("noon_broken,storm,dusk,lamps,snow,sea,aurora_sea", c.name) : !among(only, c.name))) continue;
    for (const bool moving : {false, true}) {
      c.still = !moving, c.rate = steps_rate, options.frames = moving ? 100 : 200;
      const auto draw = [&](bool by_clock, std::vector<Blocks>& out) {
        g::RefCntAutoPtr<g::ITexture> kept[kLooked];
        int frame = 0;
        s::only.inputs = [=](s::Sky::Inputs& in) {
          in.small_by_clock = by_clock || storm_half || haze_steps, in.cloud_light_slow = light_slow, in.cloud_light_lean = by_clock && low_sun;
          in.cloud_haze_steps = by_clock && haze_steps;
          if (storm_half) in.checker_clouds = in.checker_storm = by_clock;
        };
        s::only.after_fog = [&](g::IDeviceContext& x, g::ITexture* color) {
          if (const int at = frame++ - (options.frames - kLooked); at >= 0 && at < kLooked) s::Sky::copy_of(&x, color, kept[at]);
        };
        if (!run(host, pictures, c, options).ok) return false;
        for (auto& texture : kept) {
          Field f;
          if (!texture || !host.read(texture, f)) return false;
          Blocks b{f.width / kBlock, f.height / kBlock, {}};
          b.light.resize(size_t(b.w) * b.h * 3);
          for (uint32_t y = 0; y < b.h * kBlock; ++y)
            for (uint32_t i = 0; i < b.w * kBlock; ++i)
              for (int k = 0; k < 3; ++k) {
                const float v = f.texels[(size_t(y) * f.width + i) * 4 + k];
                b.light[(size_t(y / kBlock) * b.w + i / kBlock) * 3 + k] += std::clamp(v, 0.0f, 1.0f) / float(kBlock * kBlock);
              }
          out.push_back(std::move(b));
        }
        return true;
      };
      std::vector<Blocks> before, every, again, ours;
      const std::string what = std::string("steps by the clock: ") + c.name + (moving ? ", moving" : "");
      if (!draw(false, before) || !draw(false, every) || !draw(false, again) || !draw(true, ours)) return expect(false, what + ": the sky draws");
      // How far a block is from the middle of what it was before and is after: a jump back and forth is seen, a drift not.
      const auto jerk = [&](const std::vector<Blocks>& in, int t, size_t i) {
        return std::abs(in[t].light[i] - 0.5f * (in[t - 1].light[i] + in[t + 1].light[i]));
      };
      float step = 0.0f, own = 0.0f;
      uint64_t seen = 0, jerks[2] = {}, more = 0, blocks = 0;
      for (int t = 1; t < kLooked - 1; ++t)
        for (size_t i = 0; i < every[t].light.size(); ++i, ++blocks) {
          const auto apart = [&](const std::vector<Blocks>& in) {
            return std::abs((in[t].light[i] - every[t].light[i]) - (in[t - 1].light[i] - every[t - 1].light[i]));
          };
          step = std::max(step, apart(ours)), own = std::max(own, apart(again)), seen += apart(ours) >= 0.004f;
          const float a = jerk(every, t, i), b = jerk(ours, t, i);
          jerks[0] += a >= 0.002f, jerks[1] += b >= 0.002f, more += b >= 0.002f && b > 1.5f * a;
        }
      std::printf("%-42s the largest step of a block %.5f (the original against itself %.5f), %llu of %llu of 0.004 or more; jerks of 0.002 or more: the original's %llu, ours %llu, %llu of them more than its\n",
                  what.c_str(), step, own, static_cast<unsigned long long>(seen), static_cast<unsigned long long>(blocks),
                  static_cast<unsigned long long>(jerks[0]), static_cast<unsigned long long>(jerks[1]), static_cast<unsigned long long>(more));
      std::fflush(stdout);
      expect(step < 0.01f + own && more <= blocks / 20000, what + ": nothing jumps that does not jump in every frame's way");
    }
    ++looked;
  }
  expect(looked || !only.empty(), "steps by the clock: some case is drawn");
}

// The haze that writes what the scene becomes beside the scene (Sky::Inputs::fog_beside) against the one that the card
// blends. It rounds as the blend of AMD's cards does: there at most a handful of numbers may differ. The blend of another
// card may round otherwise: no number may be further away than the next one that a half can hold.
void the_haze_beside(Gpu& gpu, OurHost& host, Pictures& pictures, OurOptions options, const std::string& only) {
  options.full = options.still = false, options.wait = options.kept = true, options.frames = 0;
  const VkDriverId driver = gpu.device->driver_id;
  const bool amd = driver == VK_DRIVER_ID_AMD_PROPRIETARY || driver == VK_DRIVER_ID_AMD_OPEN_SOURCE || driver == VK_DRIVER_ID_MESA_RADV;
  int drawn = 0;
  for (const Case& c : cases()) {
    if (c.changing || (!only.empty() && !among(only, c.name))) continue;
    const std::string what = std::string("the haze beside the scene: ") + c.name;
    for (const bool strictly : {true, false}) {
      if (strictly && !amd) continue;
      if (strictly) gpu.gfx.on_program = strict;
      // Blended, into the other image, blended again, into an image of its own. (Once before, as above.)
      OurResult with[4];
      for (int i = -1; i < 4; ++i) {
        ours::only.fog_beside = i == 1 ? 1 : i == 3 ? 2 : 0, ours::only.fogs_moved = 0;
        OurResult r = run(host, pictures, c, options);
        expect(!r.ok || (ours::only.fogs_moved != 0) == (i == 1), what + ": the scene moves when it is drawn into the other image");
        if (i >= 0) with[i] = std::move(r);
      }
      ours::only.fog_beside = 0;
      gpu.gfx.on_program = nullptr;
      const Field &a = with[0].after[kFog], &b = with[1].after[kFog], &own = with[3].after[kFog];
      if (!with[0].ok || !with[1].ok || !with[2].ok || !with[3].ok || a.texels.empty() || a.texels.size() != b.texels.size() || b.texels.size() != own.texels.size())
        return expect(false, what + ": the sky draws");
      const Apart both = apart(a, b), self = apart(a, with[2].after[kFog]), ways = apart(b, own);
      uint64_t far = 0, high = 0;  // by more than a step, and in the upper half of the picture
      for (size_t i = 0; i < a.texels.size(); ++i) {
        if (a.texels[i] == b.texels[i]) continue;
        far += !(std::fabs(a.texels[i] - b.texels[i]) <= std::max(std::fabs(a.texels[i]), std::fabs(b.texels[i])) / 1024.0f + 6e-8f);
        high += i < a.texels.size() / 2;
      }
      std::printf("%-46s %-9s %8llu of %zu numbers differ, by %.6f at the most, %llu by more than a step, %llu in the upper half; by itself %llu\n",
                  what.c_str(), strictly ? "strictly" : "as it is", static_cast<unsigned long long>(both.other), a.texels.size(), both.worst,
                  static_cast<unsigned long long>(far), static_cast<unsigned long long>(high), static_cast<unsigned long long>(self.other));
      const bool moves = self.other != 0;
      // Which ones, for the question what the finished picture makes of them: x, y, the colour's place, blended, beside.
      for (size_t i = 0; !moves && both.other <= 40 && i < a.texels.size(); ++i)
        if (a.texels[i] != b.texels[i])
          std::printf("  at %zu %zu %zu: %.9g %.9g\n", i / 4 % a.width, i / 4 / a.width, i % 4, a.texels[i], b.texels[i]);
      std::fflush(stdout);
      ++drawn;
      expect(moves ? both.seen * 10000 <= a.texels.size() + 20000 * self.seen : far <= 20 && (!amd || both.other <= 40),
             what + ": the same picture");
      expect(moves || !ways.other, what + ": the same without another image for the scene");
    }
  }
  expect(drawn, "the haze beside the scene: some case has one");
}

// The storm's air (../../sky/fluid.h) by the leaner programs against the original's. The original takes the particles
// of a cell as the card's threads come, and a driver rounds two programs in two ways, so nothing is ever the same in
// the game. In the order of their numbers and with every sum rounded by itself, ours must have the original's places,
// speeds and clouds, to the bit. As they are in the game, ours may be no further from the original than the original is
// from itself.
void the_air_leaner(Gpu& gpu, OurHost& host) {
  constexpr uint32_t kParticles = 16384, kPattern = 128;
  // What the clouds are carried from: a map, a volume and a pattern of made up numbers.
  std::mt19937 random(1943);
  std::vector<uint8_t> texels(64 * 64 * 64 * 4);
  for (size_t i = 0; i < texels.size(); ++i) texels[i] = uint8_t(random() >> 24);
  const auto made_up = [&](const char* name, g::RESOURCE_DIMENSION type, g::TEXTURE_FORMAT format, uint32_t side,
                           uint32_t depth, uint32_t texel) {
    g::TextureDesc d;
    d.Name = name, d.Type = type, d.Width = d.Height = side, d.Format = format;
    if (type == g::RESOURCE_DIM_TEX_3D) d.Depth = depth;
    if (type == g::RESOURCE_DIM_TEX_2D_ARRAY) d.ArraySize = depth;
    d.Usage = g::USAGE_IMMUTABLE, d.BindFlags = g::BIND_SHADER_RESOURCE;
    std::vector<g::TextureSubResData> parts;
    const uint64_t slice = uint64_t(side) * side * texel;
    if (type == g::RESOURCE_DIM_TEX_3D) parts.push_back(g::TextureSubResData(texels.data(), side * texel, slice));
    else
      for (uint32_t l = 0; l < depth; ++l) parts.push_back(g::TextureSubResData(&texels[l * slice], side * texel));
    g::TextureData data(parts.data(), uint32_t(parts.size()));
    g::RefCntAutoPtr<g::ITexture> out;
    host.device->CreateTexture(d, &data, &out);
    return out;
  };
  const auto map = made_up("air, a map", g::RESOURCE_DIM_TEX_2D, g::TEX_FORMAT_RG8_UNORM, 128, 1, 2);
  const auto shape = made_up("air, a shape", g::RESOURCE_DIM_TEX_3D, g::TEX_FORMAT_RGBA8_UNORM, 64, 64, 4);
  const auto pattern = made_up("air, a pattern", g::RESOURCE_DIM_TEX_2D_ARRAY, g::TEX_FORMAT_R8_UNORM, kPattern, 4, 1);
  if (!map || !shape || !pattern) return expect(false, "the leaner air: its textures");

  struct Kind {
    const char* name;
    float pull, swirl, coriolis, sink, vorticity;
  };
  constexpr Kind kKinds[] = {{"a storm", 0.25f, 0.15f, 0.0005f, 0.0f, 1.5f},
                             {"a hurricane", 0.25f, 0.9f, 0.002f, 180.0f, 1.5f},
                             {"no swirls", 0.25f, 0.15f, 0.0005f, 0.0f, 0.0f},
                             {"pressed", 60.0f, 0.9f, 0.002f, 0.0f, 1.5f}};
  enum Way { kTheirs, kOurs, kTheirsAsTheyCome, kTheirsAgain, kOursAsTheyCome, kOursAgain, kWays };
  const auto forces = [&](const Kind& kind, int step) {
    s::FluidSim::Forces f;
    f.pull = kind.pull, f.reach = 1500.0f, f.drag = 0.1f, f.swirl = kind.swirl, f.coriolis = kind.coriolis;
    f.vorticity = kind.vorticity, f.viscosity = 0.03f, f.sink = kind.sink, f.source = 1350.0f;
    f.tracer_life = 120.0f, f.splat_weight = 0.35f, f.pattern_radius = 1000.0f;
    f.pattern_layer_a = 0.0f, f.pattern_layer_b = 1.0f, f.pattern_blend = float(step % 100) / 100.0f;
    f.pattern_turn = -0.004f * float(step), f.cells_time = float(step) / 60.0f, f.organisation = 0.6f;
    f.cloud_origin[0] = 1234.0f, f.cloud_origin[1] = -432.0f, f.cloud_scale = 9.0f, f.cloud_reset = step == 0;
    f.restart_a = step % 90 == 45, f.restart_b = step % 90 == 89;
    f.share_b = float(step % 90) / 90.0f, f.convection = 0.8f, f.convection_rate = 1.0f / 12.0f;
    f.cloud_coverage = 0.6f, f.shape_y = 0.01f * float(step), f.eye = 180.0f,
    f.eye_open = kind.sink > 0.0f ? 0.8f : 0.0f;
    return f;
  };
  // The numbers of a buffer of the card.
  const auto numbers_of = [&](g::IBuffer* from, std::vector<uint32_t>& out) {
    g::BufferDesc d = from->GetDesc();
    out.resize(size_t(d.Size / 4));
    d.Name = "the air read back", d.Usage = g::USAGE_STAGING, d.CPUAccessFlags = g::CPU_ACCESS_READ;
    d.BindFlags = g::BIND_NONE, d.Mode = g::BUFFER_MODE_UNDEFINED;
    g::RefCntAutoPtr<g::IBuffer> copied;
    host.device->CreateBuffer(d, nullptr, &copied);
    const auto copy = [&](g::IDeviceContext& x) { x.CopyBuffer(from, 0, kMove, copied, 0, d.Size, kMove); };
    if (!copied || !host.frame(copy)) return false;
    bool read = false;
    host.frame([&](g::IDeviceContext& x) {
      void* data = nullptr;
      x.MapBuffer(copied, g::MAP_READ, g::MAP_FLAG_DO_NOT_WAIT, data);
      if (!data) return;
      std::memcpy(out.data(), data, size_t(d.Size));
      x.UnmapBuffer(copied, g::MAP_READ);
      read = true;
    });
    return read;
  };
  // Where each particle is and how fast, by its number: four numbers.
  const auto air_of = [&](const s::FluidSim& sim, std::vector<uint32_t>& out) {
    std::vector<uint32_t> places, speeds, ids;
    if (!numbers_of(sim.Places(), places) || !numbers_of(sim.Speeds(), speeds)) return false;
    if (sim.Numbers() && !numbers_of(sim.Numbers(), ids)) return false;
    const size_t each = places.size() / kParticles;
    out.assign(size_t(kParticles) * 4, 0u);
    std::vector<char> seen(kParticles);
    for (size_t i = 0; i < kParticles; ++i) {
      const size_t id = ids.empty() ? i : ids[i];
      if (id >= kParticles || seen[id]) return false;  // (each of them once)
      seen[id] = 1;
      const size_t second = each == 4 ? 2 : 1;
      out[id * 4] = places[i * each], out[id * 4 + 1] = places[i * each + second];
      out[id * 4 + 2] = speeds[i * each], out[id * 4 + 3] = speeds[i * each + second];
    }
    return true;
  };
  for (const Kind& kind : kKinds) {
    s::FluidSim air[kWays];
    for (int w = 0; w < kWays; ++w) {
      s::FluidSim::Config config;
      config.particles = kParticles, config.tracers = 64, config.spacing = 18.0f;
      for (int k : {0, 2}) {
        config.domain_min[k] = config.splat_min[k] = -1400.0f;
        config.domain_max[k] = 1400.0f, config.splat_size[k] = 2800.0f;
      }
      config.splat_dims[0] = config.splat_dims[2] = 4;
      config.cloud_dims[0] = config.cloud_dims[1] = 256;
      config.lean = w == kOurs || w >= kOursAsTheyCome, config.by_number = w <= kOurs;
      if (config.by_number) gpu.gfx.on_program = strict;
      const bool made = air[w].Initialize(host.device, config, "test");
      gpu.gfx.on_program = nullptr;
      if (!made) return expect(false, "the leaner air: its programs");
      expect(bool(air[w].Numbers()) == config.lean, "the leaner air: it is the way that was asked for");
      air[w].SetCloudSource(map->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE));
      air[w].SetCloudShape(shape->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE));
      air[w].SetPattern(pattern->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE));
    }
    constexpr int kSteps = 240;
    uint64_t other_air = 0, other_clouds = 0, looked = 0;
    int first = -1;
    double apart[3] = {}, fastest = 0.0;
    uint32_t most_near = 0;
    for (int step = 0; step < kSteps; ++step) {
      const s::FluidSim::Forces f = forces(kind, step);
      for (int w = 0; w < kWays; ++w)
        host.frame([&](g::IDeviceContext& x) {
          const float centre[3] = {};
          if (!step) air[w].Seed(&x, centre, 0.0f);
          air[w].Step(&x, 1.0f / 60.0f, f, nullptr, 0, 0);
        });
      if (step > 2 && step % 30 != 29) continue;
      ++looked;
      std::vector<uint32_t> seen[2];
      Field flow[kWays], convection[kWays];
      for (int w = 0; w < kWays; ++w) {
        if (w <= kOurs && !air_of(air[w], seen[w]))
          return expect(false, "the leaner air: its particles, each of them once");
        if (!host.read(air[w].Clouds()->GetTexture(), flow[w]) ||
            !host.read(air[w].Convection()->GetTexture(), convection[w]))
          return expect(false, "the leaner air: its clouds");
      }
      uint64_t now = 0, clouds_now = 0;
      for (size_t i = 0; i < seen[0].size(); ++i) {
        if (seen[0][i] == seen[1][i] || ++now > 16) continue;
        std::printf("  step %d, particle %zu, number %zu: %08x (%.9g) and %08x (%.9g)\n", step, i / 4, i % 4,
                    seen[0][i], double(std::bit_cast<float>(seen[0][i])), seen[1][i],
                    double(std::bit_cast<float>(seen[1][i])));
      }
      const auto bits = [](const Field& a, const Field& b) {
        uint64_t n = 0;
        for (size_t i = 0; i < a.texels.size(); ++i) n += std::memcmp(&a.texels[i], &b.texels[i], sizeof(float)) != 0;
        return n;
      };
      clouds_now = bits(flow[kTheirs], flow[kOurs]) + bits(convection[kTheirs], convection[kOurs]);
      if ((now || clouds_now) && first < 0) first = step;
      other_air += now, other_clouds += clouds_now;
      if (step + 1 < kSteps) continue;
      // How far two ways are apart at the end, in the clouds' own numbers.
      const auto distance = [&](int a, int b) {
        double sum = 0.0;
        for (size_t i = 0; i < flow[a].texels.size(); ++i)
          sum += std::fabs(double(flow[a].texels[i]) - flow[b].texels[i]);
        return sum / double(flow[a].texels.size());
      };
      apart[0] = distance(kTheirsAsTheyCome, kTheirsAgain), apart[1] = distance(kOursAsTheyCome, kOursAgain);
      apart[2] = (distance(kTheirsAsTheyCome, kOursAsTheyCome) + distance(kTheirsAsTheyCome, kOursAgain) +
                  distance(kTheirsAgain, kOursAsTheyCome) + distance(kTheirsAgain, kOursAgain)) /
                 4.0;
      const auto real = [&](size_t i) { return std::bit_cast<float>(seen[0][i]); };
      for (size_t i = 0; i < kParticles; ++i) {
        fastest = std::max(fastest, std::hypot(double(real(i * 4 + 2)), double(real(i * 4 + 3))));
        if (i % 8) continue;
        uint32_t near = 0;
        for (size_t k = 0; k < kParticles; ++k)
          near += std::hypot(real(i * 4) - real(k * 4), real(i * 4 + 1) - real(k * 4 + 1)) < 45.0f;
        most_near = std::max(most_near, near);
      }
    }
    const auto n = [](uint64_t number) { return static_cast<unsigned long long>(number); };
    std::printf(
        "the leaner air, %-12s %llu looks in %d steps: %llu numbers of its particles and %llu of its clouds differ "
        "(first at step %d); "
        "%u near one at the most, up to %.1f m/s\n",
        kind.name, n(looked), kSteps, n(other_air), n(other_clouds), first, most_near, fastest);
    std::printf(
        "the leaner air, %-12s as they come, the flow map's mean distance: the original from itself %.5f, ours from "
        "itself %.5f, ours from the original %.5f\n",
        kind.name, apart[0], apart[1], apart[2]);
    expect(!other_air && !other_clouds,
           std::string("the leaner air: the same air and clouds to the bit, ") + kind.name);
    expect(fastest > 0.5, std::string("the leaner air: the air moves, ") + kind.name);
    // (A hurricane sets the air that has risen back at a place by chance: one such in ten thousand moves this number.)
    if (kind.sink > 0.0f) continue;
    expect(apart[2] <= std::max(apart[0], apart[1]) * 1.5 + 1e-6,
           std::string("the leaner air: no further from the original than that is from itself, ") + kind.name);
  }
}

// The picture after the haze of a scene that stands, `steps` times in a row while the eye moves by `move` from its place.
// Empty when one could not be drawn. (`options`: how many frames are drawn before the first one that counts.)
std::vector<Field> pictures_on_the_way(OurHost& host, Pictures& pictures, const Case& c, OurOptions options, int steps,
                                       const std::function<void(Camera&, int)>& move) {
  const uint32_t width = options.width, height = options.height;
  const auto make = [&](g::TEXTURE_FORMAT format, const void* data, uint32_t texel) {
    g::TextureDesc d;
    d.Name = "a step of the eye", d.Type = g::RESOURCE_DIM_TEX_2D, d.Width = width, d.Height = height, d.Format = format;
    d.BindFlags = g::BIND_SHADER_RESOURCE, d.Usage = data ? g::USAGE_IMMUTABLE : g::USAGE_DEFAULT;
    g::TextureSubResData sub(data, width * texel);
    g::TextureData all(&sub, 1);
    g::RefCntAutoPtr<g::ITexture> out;
    host.device->CreateTexture(d, data ? &all : nullptr, &out);
    return out;
  };
  std::vector<Field> seen;
  auto& frame = const_cast<Pictures::Frame&>(pictures.of(c, 0));
  const Pictures::Frame first = frame;
  const g::RefCntAutoPtr<g::ITexture> kept = make(g::TEX_FORMAT_RGBA16_FLOAT, nullptr, 8);
  int drawn = -1;  // (the frames before the first one that counts are many, and not known: the timed ones are)
  const auto step_to = [&](int step) {
    frame.camera = camera_of(c, 0);
    move(frame.camera, step);
    frame.camera.look(width, height);
    const View v = render(frame.camera, width, height, false);
    frame.color = make(g::TEX_FORMAT_RGBA16_FLOAT, v.color.data(), 8), frame.depth = make(g::TEX_FORMAT_R32_FLOAT, v.depth.data(), 4);
    frame.world_depth = make(g::TEX_FORMAT_R32_FLOAT, v.world_depth.data(), 4), frame.mask = make(g::TEX_FORMAT_RGBA8_UNORM, v.mask.data(), 4);
  };
  options.on_frame = [&](bool timed) {
    if (!timed) return;
    seen.emplace_back();
    host.read(kept, seen.back());
    if (++drawn + 1 < steps) step_to(drawn + 1);
  };
  s::only.after_fog = [&](g::IDeviceContext& x, g::ITexture* color) {
    g::CopyTextureAttribs copy(color, kMove, kept, kMove);
    x.CopyTexture(copy);
  };
  const bool ok = run(host, pictures, c, options).ok;
  s::only.after_fog = nullptr;
  frame = first;
  if (!ok || seen.size() != size_t(steps)) seen.clear();
  return seen;
}

// The same where the most changes while a map is on its way: a plane at 110 m/s under broken clouds, its look on the ground,
// and a day of five minutes. Each picture of half a second beside the original's way, and how much the difference itself
// changes from one picture to the next, which is what an eye would see when a new map takes the old one's place. It may
// be no more than what the original itself shows at 30 frames a second, where a whole map comes in every tenth of a second.
void the_shadow_in_flight(OurHost& host, Pictures& pictures, OurOptions options, const std::string& folder) {
  constexpr int kSteps = 60, kFirst = 24;  // (the day begins to run at the first one)
  options.wait = options.lean = true, options.full = options.still = false, options.timed = kSteps, options.frames = 60 + kSteps;
  for (Case c : cases()) {
    if (std::strcmp(c.name, "noon_broken")) continue;
    c.still = true, c.weapon = false;
    for (const bool fast_day : {false, true}) {
      c.hour = fast_day ? 8.0 : 12.0;
      const auto draw = [&](int way) {  // 0 the original's at 60 frames a second, 1 its maps of 30, 2 ours
        int frame = 0, at = 0;  // (how many frames there are before the first step is not known)
        s::only.inputs = [&](s::Sky::Inputs& in) {
          // (A clock that jumps by a second in every sixth frame asks for a whole map there, and for nothing in between.)
          in.cloud_shadow_even = way != 0, in.cloud_shadow_slow = shadow_slow, in.cloud_shadow_clock = way == 1 ? double(frame / 6) : double(frame) / 60.0;
          ++frame;
          if (fast_day) in.hour += double(at) / 60.0 * 24.0 / 300.0;
        };
        std::vector<Field> seen = pictures_on_the_way(host, pictures, c, options, kSteps, [&](Camera& eye, int step) {
          at = step;
          eye.eye[0] = -500.0f + 1.83f * float(step), eye.eye[1] = 420.0f, eye.eye[2] = -500.0f + 0.4f * float(step), eye.yaw = 40.0f, eye.pitch = -14.0f;
        });
        s::only.inputs = nullptr;
        return seen;
      };
      draw(0);
      const std::vector<Field> one = draw(0);
      const std::string what = std::string("the clouds' shadow map, evenly: a plane under the clouds, ") + (fast_day ? "a day of five minutes" : "noon");
      if (one.empty()) return expect(false, what + ": the sky draws");
      struct Way {
        std::vector<Field> pictures;
        uint64_t seen = 0, jumps = 0;
        float worst = 0.0f, jump = 0.0f;
      } ways[2];
      size_t at = kFirst;
      for (int w = 0; w < 2; ++w) {
        Way& way = ways[w];
        const std::vector<Field>& two = way.pictures = draw(1 + w);
        if (two.size() != one.size()) return expect(false, what + ": the sky draws");
        for (size_t k = kFirst; k < one.size(); ++k) {
          const Apart both = apart(one[k], two[k]);
          if (w && both.worst > way.worst) at = k;
          way.seen = std::max(way.seen, both.seen), way.worst = std::max(way.worst, both.worst);
          for (size_t i = 0; k > kFirst && i < one[k].texels.size(); ++i) {
            const float now = two[k].texels[i] - one[k].texels[i], before = two[k - 1].texels[i] - one[k - 1].texels[i];
            way.jump = std::max(way.jump, std::fabs(now - before)), way.jumps += std::fabs(now - before) >= 1.0f / 255.0f;
          }
        }
        std::printf("%s, %s: %d pictures: at the most %llu of %zu numbers of one differ by 0.004 or more, by %.6f at the most; from one picture to the next "
                    "the difference moves by %.6f at the most, by a 255th or more in %llu numbers of all\n",
                    what.c_str(), w ? "ours" : "the original's of 30 frames", kSteps - kFirst, static_cast<unsigned long long>(way.seen), one[0].texels.size(),
                    way.worst, way.jump, static_cast<unsigned long long>(way.jumps));
        std::fflush(stdout);
      }
      const std::vector<Field>& two = ways[1].pictures;
      if (!folder.empty()) {
        // The difference, a hundred times as strong round a middle grey, and the picture.
        for (const bool difference : {true, false}) {
          std::ofstream out(std::filesystem::path(folder) / (std::string("shadow_") + (fast_day ? "day" : "noon") + (difference ? "_difference" : "") + ".ppm"), std::ios::binary);
          out << "P6\n" << options.width << " " << options.height << "\n255\n";
          for (size_t i = 0; i < one[at].texels.size(); ++i)
            if (i % 4 != 3) {
              const float v = difference ? 0.5f + 100.0f * (two[at].texels[i] - one[at].texels[i]) : std::sqrt(std::max(one[at].texels[i], 0.0f) / 2.0f);
              out.put(char(uint8_t(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f)));
            }
        }
      }
      // (Theirs jumps by 0.011 to 0.043 from run to run at noon, so the slow way is held to the middle of that.)
      const Way &theirs = ways[0], &ours = ways[1];
      expect(ours.seen <= 3 * theirs.seen + one[0].texels.size() / 1000 && ours.worst <= 3.0f * theirs.worst + 0.004f && ours.jump <= 2.0f * std::max(theirs.jump, shadow_slow ? 0.02f : 0.0f) + 0.004f,
             what + ": what the original shows at 30 frames a second");
    }
  }
}

// The share of a frame where the frame rate jumps: between 30 and 144 frames a second at every frame, and stops of 0.2 s.
// Never more than a third of the map in a frame, and after a stop a whole new map in 0.2 s.
void the_shadow_in_steps(OurHost& host, Pictures& pictures, OurOptions options) {
  options.wait = options.lean = true, options.full = options.still = false, options.timed = 1, options.frames = 240;
  std::vector<std::pair<double, uint32_t>> shares;
  double now = 0.0;
  s::only.after_sky = [&](const bf::render::weather::Sky& sky) { shares.push_back({now, sky.cloud_shadow_share()}); };
  int frame = 0;
  s::only.inputs = [&](s::Sky::Inputs& in) {
    now += frame % 50 == 49 ? 0.2 : frame % 2 ? 1.0 / 30.0 : 1.0 / 144.0;
    ++frame;
    in.cloud_shadow_even = true, in.cloud_shadow_clock = now;
  };
  for (Case c : cases())
    if (!std::strcmp(c.name, "day")) c.still = true, run(host, pictures, c, options);
  s::only.inputs = nullptr, s::only.after_sky = nullptr;
  size_t first = 0;
  while (first < shares.size() && shares[first].second != 512) ++first;
  uint32_t most = 0, rows = 0, maps = 0;
  double whole = first < shares.size() ? shares[first].first : 0.0, longest = 0.0, stopped = 0.0, after_stop = 0.0;
  for (size_t i = first + 1; i < shares.size(); ++i) {
    most = std::max(most, shares[i].second), rows += shares[i].second;
    if (shares[i].first - shares[i - 1].first > 0.15) stopped = shares[i].first;
    if (rows < 512) continue;
    if (stopped) after_stop = std::max(after_stop, shares[i].first - stopped), stopped = 0.0;
    longest = std::max(longest, shares[i].first - whole), whole = shares[i].first, rows -= 512, ++maps;
  }
  std::printf("the clouds' shadow map, evenly: a frame rate that jumps: %zu frames, %u maps, %u rows in a frame at the most, %.3f s from one map to the next at the most, %.3f s from a stop to a new one\n",
              shares.size() - std::min(first + 1, shares.size()), maps, most, longest, after_stop);
  expect(maps > 20 && most <= 176 && rows < 512, "the clouds' shadow map, evenly: never more than a third of it in a frame");
  expect(after_stop > 0.0 && after_stop <= 0.2 && longest <= 0.4, "the clouds' shadow map, evenly: a new map soon after a stop");
}

// A single point that is far brighter than what lies around it can be seen, though it is one of a million: it comes and goes
// while the eye moves. Sixty pictures of the slab and of the roof that is gone, each a small step from the last, from a
// hundredth of a texel to centimetres: ours may leave no more such points than the original's text does.
void points_on_the_snow(OurHost& host, Pictures& pictures, OurOptions options, const std::string& only) {
  constexpr int kSteps = 60;
  const uint32_t width = options.width, height = options.height;
  const auto away = [](int step) {  // metres
    return step < 20 ? 4e-5f * float(step) : step < 40 ? 1e-3f * float(step - 19) : 0.02f * float(step - 38);
  };
  for (Case c : cases()) {
    const bool roof = !std::strcmp(c.name, "snow_roof");
    if ((!roof && std::strcmp(c.name, "snow")) || (!only.empty() && !among(only, roof ? "roof" : "slab"))) continue;
    c.name = roof ? "the roof that is gone" : "before the slab", c.camera = 14, c.still = true, c.weapon = c.falling = false;
    const int before = roof ? c.frames : 30;
    options.wait = true, options.full = false, options.frames = before + kSteps, options.timed = kSteps;
    std::vector<Field> seen[2];
    for (const bool ours : {false, true}) {
      options.lean = ours;
      seen[ours] = pictures_on_the_way(host, pictures, c, options, kSteps, [&](Camera& eye, int step) {
        eye.eye[0] += away(step), eye.eye[2] += 0.5f * away(step);
      });
      if (seen[ours].empty()) return expect(false, std::string(c.name) + ": the steps are drawn");
    }
    // A point: its brightest channel stands this far over all eight around it, or under them. The scene has such points of
    // its own. Of interest are those that one of the two has and the other has not, or has otherwise.
    constexpr float kOver = 0.1f, kOther = 0.05f;
    const auto most = [&](const Field& f, size_t x, size_t y) {
      const float* p = &f.texels[(y * width + x) * 4];
      return std::max({p[0], p[1], p[2]});
    };
    const auto stands = [&](const Field& f, size_t x, size_t y) {
      float high = 0.0f, low = 1e9f;
      for (size_t j = y - 1; j <= y + 1; ++j)
        for (size_t i = x - 1; i <= x + 1; ++i)
          if (i != x || j != y) high = std::max(high, most(f, i, j)), low = std::min(low, most(f, i, j));
      return std::max(most(f, x, y) - high, low - most(f, x, y));
    };
    // (And what comes and goes: from one picture to the next while the eye moves by a hundredth of a texel at a time.)
    uint64_t points[2] = {}, alone[2] = {}, with[2] = {}, brighter[2] = {}, turned[2] = {}, other = 0, other_in = 0;
    for (int k = 0; k < kSteps; ++k) {
      const Field *f[2] = {&seen[0][size_t(k)], &seen[1][size_t(k)]};
      uint64_t here[2] = {}, differ = 0;
      for (size_t y = 1; y + 1 < height; ++y)
        for (size_t x = 1; x + 1 < width; ++x) {
          const float out[2] = {stands(*f[0], x, y), stands(*f[1], x, y)};
          for (int w = 0; w < 2; ++w)
            points[w] += out[w] > kOver, turned[w] += k > 0 && k < 20 && std::fabs(most(*f[w], x, y) - most(seen[w][size_t(k) - 1], x, y)) >= kOver;
          if (std::fabs(most(*f[0], x, y) - most(*f[1], x, y)) < kOther) continue;
          ++differ, ++brighter[most(*f[1], x, y) > most(*f[0], x, y)];
          const int w = out[1] > out[0];
          here[w] += out[w] > kOver;
          if (other + differ <= 8)
            std::printf("  picture %2d, %4zu %3zu: the original's text %.3f, %.3f from what is around it; ours %.3f, %.3f\n", k, x, y,
                        most(*f[0], x, y), out[0], most(*f[1], x, y), out[1]);
        }
      other += differ, other_in += differ != 0;
      for (int w = 0; w < 2; ++w) alone[w] += here[w], with[w] += here[w] != 0;
    }
    const auto u = [](uint64_t n) { return static_cast<unsigned long long>(n); };
    std::printf("%s, %d pictures: %llu pixels that differ by %.2f or more, in %llu of them; the original's text is the brighter one %llu times, ours %llu times\n",
                c.name, kSteps, u(other), kOther, u(other_in), u(brighter[0]), u(brighter[1]));
    std::printf("  points, the scene's own too: the original's text %llu, ours %llu\n", u(points[0]), u(points[1]));
    std::printf("  pixels that change by %.1f or more between two of the first 20 pictures: the original's text %llu, ours %llu\n", kOver, u(turned[0]), u(turned[1]));
    std::printf("  the original's text alone has %llu in %llu pictures, ours alone %llu in %llu pictures\n", u(alone[0]), u(with[0]), u(alone[1]), u(with[1]));
    std::fflush(stdout);
    expect(alone[1] <= alone[0] + 2, std::string(c.name) + ": ours leaves no more single points than the original's text");
    expect(turned[1] <= turned[0] + turned[0] / 10 + 10, std::string(c.name) + ": and no more pixels come and go");
  }
}

// The lying snow in half of the pixels while the eye turns: what a still picture hides. Forty pictures, each turned by a
// share of a pixel, as when somebody looks round slowly. What moves over the screen goes on as it went; what goes there and
// back from one picture to the next flickers. Printed for the whole pass and for the half one.
void half_the_snow_turning(OurHost& host, Pictures& pictures, OurOptions options, const std::string& only) {
  constexpr int kSteps = 40;
  constexpr float kPixels = 0.37f;  // a picture
  std::vector<Case> all;
  for (Case c : cases())
    for (const char* name : {"snow", "blizzard"})
      if (!std::strcmp(c.name, name)) all.push_back(c);
  for (const auto& [name, camera] : {std::pair{"snow_under_slab", 2}, {"snow_houses", 13}, {"snow_slab", 14}}) {
    Case c = all[0];
    c.name = name, c.camera = camera, all.push_back(c);
  }
  for (Case c : all) {
    if (!only.empty() && !among(only, c.name)) continue;
    c.still = true, c.weapon = c.falling = false;
    options.wait = true, options.full = false, options.frames = 30 + kSteps, options.timed = kSteps;
    uint64_t back[2] = {}, seen_back[2] = {}, off = 0, texels = 0;
    double sum[2] = {};
    std::vector<Field> seen[2];
    for (const bool half : {false, true}) {
      ours::only.half_snow = half;
      seen[half] = pictures_on_the_way(host, pictures, c, options, kSteps, [&](Camera& eye, int step) {
        eye.yaw += kPixels * float(step) * eye.fov / float(options.width);
      });
      ours::only.half_snow = false;
      if (seen[half].empty()) return expect(false, std::string(c.name) + ": the turn is drawn");
      for (size_t k = 1; k + 1 < seen[half].size(); ++k) {
        const std::vector<float>&a = seen[half][k - 1].texels, &b = seen[half][k].texels, &z = seen[half][k + 1].texels;
        for (size_t i = 0; i < b.size(); i += 4) {
          float most = 0.0f;
          for (size_t j = i; j < i + 3; ++j)
            if ((b[j] > a[j]) == (b[j] > z[j])) most = std::max(most, std::min(std::fabs(b[j] - a[j]), std::fabs(b[j] - z[j])));
          sum[half] += most, back[half] += most >= 0.04f, seen_back[half] += most >= 0.1f;
        }
      }
    }
    for (int k = 0; k < kSteps; ++k)
      for (size_t i = 0; i < seen[0][size_t(k)].texels.size(); i += 4, ++texels)
        off += std::fabs(seen[0][size_t(k)].texels[i + 1] - seen[1][size_t(k)].texels[i + 1]) >= 0.04f;
    const double of = double(texels) / 100.0;
    std::printf("the snow in half of the pixels while the eye turns: %-16s goes there and back by 0.04 or more: whole %.3f%%, half "
                "%.3f%%; by 0.1: %.3f%%, %.3f%%; in the mean %.5f, %.5f; off by 0.04 from the whole %.2f%%\n",
                c.name, double(back[0]) / of, double(back[1]) / of, double(seen_back[0]) / of, double(seen_back[1]) / of,
                sum[0] / double(texels), sum[1] / double(texels), double(off) / of);
    std::fflush(stdout);
    expect(back[1] <= back[0] + back[0] / 50 + 10 && seen_back[1] <= seen_back[0] + seen_back[0] / 50 + 10,
           std::string("the snow in half of the pixels: no more flickers while the eye turns, ") + c.name);
  }
}

// After a rain the ground dries in half an hour and more. On the way no place of the card's map is wetter than the processor
// has it (Sky::wet_most), and once the haze leaves its wet look out nothing is wet enough to show. The rain comes back at
// once.
void the_ground_dries(OurHost& host, Pictures& pictures, uint32_t width, uint32_t height) {
  Case c{"the ground dries"};
  c.hour = 12.0, c.cover = 0.0f, c.wind = 1.0f, c.water = true;
  s::Sky sky;
  settings(c, sky);
  double now = 9000.0;
  host.clock(now);
  if (!sky.Load(host.device)) return expect(false, "the ground dries: the sky loads");
  const Pictures::Frame& frame = pictures.of(c, 0);
  const Pictures::Shadows& shadows = pictures.shadows(c);
  const auto draw = [&] {
    s::Sky::Inputs in = inputs(c, frame.camera, now - 9000.0, width, height);
    in.fog_full = in.cloud_full = true;
    in.color = pictures.color;
    in.depth_srv = const_cast<g::ITexture*>(frame.depth.RawPtr())->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE);
    bool drawn = false;
    host.frame([&](g::IDeviceContext& x) { drawn = sky.Apply(&x, in); });
    if (!drawn) return false;
    add_world(in, pictures, frame, shadows);
    host.frame([&](g::IDeviceContext& x) { sky.Fog(&x, in); });
    return true;
  };
  for (const double give_up = host.real_ms() + 120000.0; !draw();)
    if (host.real_ms() > give_up) return expect(false, "the ground dries: the sky draws");
  const auto on = [&](int frames) { for (int i = 0; i < frames; ++i) host.clock(now += 0.5), draw(); };
  on(12);
  expect(sky.dry_world(), "the ground dries: it is dry before the rain");
  s::SetRainMap(0.8f, -1.0f);
  on(1);
  expect(!sky.dry_world(), "the ground dries: the rain is there at once");
  on(240);
  Field map;
  host.read(sky.rain_map(), map);
  const float rained = wettest(map);
  expect(wettest(map, 0) > 0.5f && !sky.rainless_world(), "the ground dries: while it rains something falls");
  expect(rained > 0.5f && !sky.dry_world(), "the ground dries: two minutes of rain soak it");
  s::SetRainMap(-1.0f, -1.0f);
  const double from = now;
  // (The rain at the eye is read back from the card, so the last of it is known a moment later.)
  int until = 0;
  while (!sky.rainless_world() && until < 20) on(1), ++until;
  std::printf("the ground dries: nothing falls any more %.1f s after the rain\n", 0.5 * until);
  host.read(sky.rain_map(), map);
  expect(sky.rainless_world() && !sky.dry_world() && wettest(map) > 0.3f, "the ground dries: after the rain nothing falls and the ground is wet");
  int looks = 0, over = 0, falls = 0;
  float at_dry = -1.0f, least = 1.0f;
  for (; at_dry < 0.0f && now - from < 7200.0; ++looks) {
    on(40);
    host.read(sky.rain_map(), map);
    const float wet = wettest(map);
    falls += !sky.rainless_world() || wettest(map, 0) != 0.0f;
    over += wet > sky.wet_most(), least = std::min(least, sky.wet_most() - wet);
    if (sky.dry_world()) at_dry = wet;
  }
  std::printf("the ground dries: %.3f wet after two minutes of rain, taken for dry %.0f minutes after it, then %.5f wet; %d looks, over what the "
              "processor has %d times, by the least under it %.5f\n", rained, (now - from) / 60.0, at_dry, looks, over, least);
  expect(looks > 20 && !over, "the ground dries: no place is wetter than the processor has it");
  expect(!falls, "the ground dries: it rains on no place of the map once nothing falls");
  expect(at_dry >= 0.0f && at_dry < 0.002f, "the ground dries: once it is taken for dry nothing in it is wet");
  s::SetRainMap(0.8f, -1.0f);
  on(1);
  expect(!sky.dry_world() && !sky.rainless_world(), "the ground dries: the next rain is there at once");
  s::SetRainMap(-1.0f, -1.0f);
}

// A level that loads (SnapWorld) takes the match's world at once and dries what the last level's rain and snow left, also
// when the weather stays as it was: a server with a steady storm has a dry ground at the start of every map.
void a_level_loads() {
  api::WorldState told;
  told.valid = true, told.weather = 0.9f, told.cloud_cover = 0.8f;
  api::SetWorldState(told);
  s::World world;
  world.now();
  const uint32_t before = world.snaps();
  world.now();
  expect(world.snaps() == before, "a level loads: nothing jumps before it");
  api::SnapWorld(20.0);
  const float same = world.now().storm;
  expect(world.snaps() == before + 1, "a level loads: the last one's rain dries with the weather as it was");
  told.weather = 0.1f;
  api::SetWorldState(told);
  const float other = world.now().storm;
  expect(world.snaps() == before + 2, "a level loads: and once more as its own weather comes");
  expect(same > 0.899f && other < 0.101f, "a level loads: its weather is there at once");
  // From a foggy Reborn Operations match into a Classic one: a level loads between them, so nothing of the fog is left that
  // would keep the haze's pass drawing. Without a level (the benchmark's Classic scene) it fades out as any change does.
  const auto haze = [&] {
    const api::WorldState w = world.now();
    s::Sky::Inputs in;
    in.fog = w.fog, in.ground_fog = w.ground_fog, in.weather = w.weather;
    return s::Sky::FogWanted(in);
  };
  const auto tell = [&](float fog) {
    told.fog = told.ground_fog = fog, told.weather = 0.0f, told.day_night = fog > 0.0f;
    api::SetWorldState(told);
  };
  const bool horizon = s::HorizonHaze(), mirror = s::SeaReflection();
  s::SetHorizonHaze(false), s::SetSeaReflection(false);
  tell(0.35f);
  expect(haze(), "Classic after a Reborn match: the fog is drawn before it");
  api::SnapWorld(0.0);
  tell(0.0f);
  expect(haze(), "Classic after a Reborn match: in the same level the fog fades out");
  api::SnapWorld(20.0);
  expect(!haze(), "Classic after a Reborn match: a level loads, and no haze is left to draw");
  s::SetHorizonHaze(horizon), s::SetSeaReflection(mirror);
  api::SnapWorld(0.0);
  api::SetWorldState({});
}

// A match begins on a clear day, and then it snows. The program of the haze with the lying snow in it takes the driver
// seconds the first time. No frame waits for that: the snow is on the ground when it is there, and stays, and the picture
// is then that of a sky that waited for everything. (Before all other cases: what they draw with is made by then.)
void it_begins_to_snow(Gpu& gpu, OurHost& host, Pictures& pictures, uint32_t width, uint32_t height) {
  using Turn = bf::render::backend::Pool::Turn;
  bf::render::backend::Pool& pool = *gpu.device->pool;
  pool.set_workers({[] {}, [](bool) {}});  // the test works itself
  const s::PipelineList list = s::pipeline_recipes(s::WeatherSettings());
  gpu.gfx.make_ahead(list.recipes, list.first, [&](const char* name) { return s::MakeShader(&gpu.gfx, name); });
  while (pool.work(Turn::kNext)) {
  }
  // (What stands behind is not begun, as in a match that is joined soon after the program's start.)
  Case c{"it snows"};
  c.hour = 11.0, c.cover = 0.4f, c.camera = 4;
  const Pictures::Frame& frame = pictures.of(c, 0);
  const Pictures::Shadows& shadows = pictures.shadows(c);
  constexpr int kClear = 40, kMore = 20;
  int frames = 0, bare = 0, gone = 0;  // in all, without the snow since it is cold, without it after it came
  bool came = false;
  Field last[2];
  for (const bool wait : {false, true}) {
    s::Sky sky;
    settings(c, sky);
    double now = 5000.0;
    host.clock(now);
    if (!sky.Load(host.device)) return expect(false, "it snows: the sky loads");
    const auto draw = [&](double seconds, bool fog) {
      s::Sky::Inputs in = inputs(c, frame.camera, seconds, width, height);
      in.cloud_reach = in.fog_lean = true, in.variants_wait = wait;
      in.color = pictures.color;
      in.depth_srv = const_cast<g::ITexture*>(frame.depth.RawPtr())->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE);
      bool drawn = false;
      host.frame([&](g::IDeviceContext& x) {
        x.CopyTexture(g::CopyTextureAttribs(const_cast<g::ITexture*>(frame.color.RawPtr()), kMove, pictures.color, kMove));
        drawn = sky.Apply(&x, in);
      });
      add_world(in, pictures, frame, shadows);
      if (drawn && fog) host.frame([&](g::IDeviceContext& x) { drawn = sky.Fog(&x, in); });
      return drawn;
    };
    for (const double give_up = host.real_ms() + 120000.0; !draw(7200.0, false);)
      if (host.real_ms() > give_up) return expect(false, "it snows: the sky draws");
    Field clear, one;
    // The snow can come before the leaner programs of the clouds and the haze are made. Until then wider ones draw, which round
    // otherwise. So the last frames count from the moment when none is being made any more: what is wrong then stays wrong.
    int more = 0;
    for (int i = 1; wait ? i <= frames : more < kMore; ++i) {
      const double t = double(i) / 60.0;
      if (i == kClear + 1) host.read(pictures.color, clear), s::SetSnow(-8.0f, 1.0f);
      host.clock(now + t);
      pool.tell(uint64_t(i));
      if (!draw(7200.0 + t, true)) return expect(false, "it snows: every frame is drawn");
      if (wait || i <= kClear) continue;
      host.read(pictures.color, one);
      double white = 0.0;
      for (size_t k = 0; k < one.texels.size(); ++k) white += std::fabs(one.texels[k] - clear.texels[k]);
      const bool lies = white / double(one.texels.size()) > 0.02;
      frames = i, bare += !came && !lies, gone += came && !lies, came = came || lies;
      more = came && !sky.programs_being_made() ? more + 1 : 0;
      if (i > 60 * 600) break;
    }
    host.read(pictures.color, last[wait]);
    if (wait) continue;
    expect(more == kMore, "it snows: every program is made in the end");
    const bf::render::backend::Pool::Stats made = pool.stats();
    expect(!made.here && !made.waited, "it snows: the thread that draws makes no pipeline, and waits for none");
  }
  s::SetSnow(15.0f, -1.0f);
  const Apart both = apart(last[0], last[1]);
  std::printf("it snows: %d frames without the snow, then %d with it, %d of them without it again; %llu numbers of the last picture "
              "differ, by %.5f at the most, %llu by 0.004 or more\n", bare, frames - kClear - bare, gone, static_cast<unsigned long long>(both.other),
              both.worst, static_cast<unsigned long long>(both.seen));
  expect(came && !gone, "it snows: the snow comes, and stays");
  expect(!last[0].texels.empty() && both.seen * 10000 < last[0].texels.size(), "it snows: the picture is that of a sky that waited for its pipelines");
  pool.end_workers();
}

// An effect that is switched on in a match, and the snow on the ground: the workers make their pipelines next, and the
// frames are drawn without the effect until they are there.
void an_effect_comes_on(Gpu& gpu) {
  using Turn = bf::render::backend::Pool::Turn;
  bf::render::backend::Pool& pool = *gpu.device->pool;
  pool.set_workers({[] {}, [](bool) {}});
  const auto program = [&](const char* name) { return s::MakeShader(&gpu.gfx, name); };
  s::WeatherSettings player;
  player.night_glow = player.night_lamps = 0.0, player.sun_rays = 0, player.sun_flare = false;
  s::LateEffects late;
  late.listed(player);
  const auto drawn_with = [&] {
    s::WeatherSettings settings = player;
    late.settle(settings, gpu.gfx, program);
    return settings;
  };
  drawn_with();
  expect(!pool.left(Turn::kNext), "an effect comes on: nothing is made while all is as it was");
  player.night_glow = 0.5, player.sun_rays = 1;
  s::WeatherSettings now = drawn_with();
  expect(!now.night_glow && !now.sun_rays && now.weather_particles && pool.left(Turn::kNext),
         "an effect comes on: the frames go on without it, and its pipelines are asked for");
  while (pool.work(Turn::kNext)) {
  }
  now = drawn_with();
  expect(now.night_glow == 0.5 && now.sun_rays == 1 && !pool.left(Turn::kNext), "an effect comes on: it is drawn when they are there");
  player.temperature = -4.0;
  now = drawn_with();
  expect(now.temperature == -4.0 && now.sun_rays == 1 && pool.left(Turn::kNext), "an effect comes on: the lying snow's haze is made next as it grows cold");
  while (pool.work(Turn::kNext)) {
  }
  player.sun_rays = 0, drawn_with(), player.sun_rays = 1;
  now = drawn_with();
  expect(now.sun_rays == 1 && !pool.left(Turn::kNext), "an effect comes on: a second time it is there at once");
  pool.end_workers();
}

// Plates over most of a texture, each turned its own way, with `metres` for the whole width of it: what a gun or a
// vehicle shows, as the game's memory has it.
weather_test::WetModel wet_plates(bool weapon, float metres) {
  const auto word = [](std::vector<uint8_t>& out, uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(uint8_t(v >> shift));
  };
  const auto real = [&](std::vector<uint8_t>& out, float v) { word(out, std::bit_cast<uint32_t>(v)); };
  weather_test::WetModel m;
  m.weapon = weapon, m.uv_32 = m.index_32 = true, m.uv = 12, m.bone = 20, m.stride = 24;
  m.constants.assign(1024, 0.0f);
  constexpr int kSide = 5;
  for (int i = 0; i < kSide * kSide; ++i) {
    const float turn = 0.7f * float(i), lean = 0.35f * float(i % 7), size = metres / float(kSide) * 0.94f;
    const float a[3] = {std::cos(turn) * std::cos(lean), std::sin(lean), std::sin(turn) * std::cos(lean)};
    const float b[3] = {-std::cos(turn) * std::sin(lean), std::cos(lean), -std::sin(turn) * std::sin(lean)};
    const uint32_t first = uint32_t(m.vertices.size() / m.stride);
    for (int corner = 0; corner < 4; ++corner) {
      const float u = corner & 1 ? 1.0f : 0.0f, v = corner & 2 ? 1.0f : 0.0f;
      for (int k = 0; k < 3; ++k) real(m.vertices, 0.1f * float(k == 0 ? i : 0) + (a[k] * u + b[k] * v) * size);
      real(m.vertices, (float(i % kSide) + 0.03f + 0.94f * u) / float(kSide));
      real(m.vertices, (float(i / kSide) + 0.03f + 0.94f * v) / float(kSide));
      word(m.vertices, 0);
    }
    for (const uint32_t k : {0u, 1u, 2u, 2u, 1u, 3u}) word(m.indices, first + k);
  }
  m.count = uint32_t(m.indices.size() / 4);
  if (weapon) m.constants[255 * 4] = 3.0f;
  else m.world_register = 9;
  return m;
}
// How the model stands at a step: a gun sways, a vehicle goes over the ground.
void wet_stand(weather_test::WetModel& m, float angle) {
  const float c = std::cos(angle), n = std::sin(angle);
  const float rows[12] = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, c, -n, 0.0f, 0.0f, n, c, 0.0f};
  std::copy(rows, rows + 12, &m.constants[size_t(m.weapon ? 17 : 9) * 4]);
}
// A model's colour or its relief with all levels, in one of several patterns.
g::RefCntAutoPtr<g::ITexture> wet_picture(OurHost& host, uint32_t width, uint32_t height, bool relief,
                                          float pattern = 90.0f) {
  std::vector<std::vector<uint8_t>> levels;
  std::vector<g::TextureSubResData> subs;
  for (uint32_t w = width, h = height;; w = std::max(w / 2, 1u), h = std::max(h / 2, 1u)) {
    std::vector<uint8_t>& texels = levels.emplace_back(size_t(w) * h * 4);
    for (uint32_t i = 0; i < w * h; ++i) {
      const float x = (float(i % w) + 0.5f) / float(w), y = (float(i / w) + 0.5f) / float(h);
      const float grain = 0.5f + 0.5f * std::sin(x * pattern + 3.0f * std::sin(y * 21.0f)),
                  fine = float(w) / float(width);
      const bool wood = x > 0.8f;
      const float c[4] = {relief ? 0.5f + 0.2f * fine * std::sin(x * 201.0f)
                          : wood ? 0.45f + 0.2f * grain
                                 : 0.26f + 0.1f * grain,
                          relief ? 0.5f + 0.2f * fine * std::sin(y * 100.0f)
                          : wood ? 0.27f + 0.1f * grain
                                 : 0.24f + 0.1f * grain,
                          relief ? 0.9f
                          : wood ? 0.09f
                                 : 0.2f + 0.1f * grain,
                          0.6f + 0.4f * grain};
      for (int k = 0; k < 4; ++k) texels[size_t(i) * 4 + size_t(k)] = uint8_t(std::lround(c[k] * 255.0f));
    }
    if (w == 1 && h == 1) break;
  }
  for (size_t i = 0; i < levels.size(); ++i)
    subs.push_back(g::TextureSubResData(levels[i].data(), uint64_t(std::max(width >> i, 1u)) * 4));
  g::TextureDesc d;
  d.Name = "a model's texture", d.Type = g::RESOURCE_DIM_TEX_2D_ARRAY, d.ArraySize = 1, d.Width = width,
  d.Height = height;
  d.MipLevels = uint32_t(levels.size());
  d.Format = g::TEX_FORMAT_RGBA8_UNORM, d.BindFlags = g::BIND_SHADER_RESOURCE;
  g::TextureData data(subs.data(), uint32_t(subs.size()));
  g::RefCntAutoPtr<g::ITexture> out;
  host.device->CreateTexture(d, &data, &out);
  return out;
}
g::RefCntAutoPtr<g::ITexture> wet_target(OurHost& host, uint32_t width, uint32_t height) {
  g::TextureDesc d;
  d.Name = "a wet texture", d.Type = g::RESOURCE_DIM_TEX_2D_ARRAY, d.Width = width, d.Height = height, d.ArraySize = 1;
  d.Format = g::TEX_FORMAT_RGBA8_UNORM, d.MipLevels = 0;
  d.BindFlags = g::BIND_SHADER_RESOURCE | g::BIND_RENDER_TARGET, d.MiscFlags = g::MISC_TEXTURE_FLAG_GENERATE_MIPS;
  g::RefCntAutoPtr<g::ITexture> out;
  host.device->CreateTexture(d, nullptr, &out);
  return out;
}
// As the wet copies' pass reads a model's texture: one picture, not a list of one.
g::RefCntAutoPtr<g::ITextureView> wet_view(g::ITexture* of) {
  g::TextureViewDesc plain;
  plain.ViewType = g::TEXTURE_VIEW_SHADER_RESOURCE, plain.TextureDim = g::RESOURCE_DIM_TEX_2D;
  g::RefCntAutoPtr<g::ITextureView> out;
  of->CreateView(plain, &out);
  return out;
}
// How many numbers of all their levels differ; ~0: they cannot be compared.
uint64_t wet_apart(Gpu& gpu, g::ITexture* a, g::ITexture* b, uint64_t* of = nullptr) {
  uint64_t other = 0;
  if (!a || !b || a->GetDesc().MipLevels != b->GetDesc().MipLevels) return ~0ull;
  for (uint32_t level = 0; level < a->GetDesc().MipLevels; ++level) {
    Picture x, y;
    if (!read(gpu, a, x, level) || !read(gpu, b, y, level) || x.texels.size() != y.texels.size() || x.texels.empty())
      return ~0ull;
    for (size_t i = 0; i < x.texels.size(); ++i) other += x.texels[i] != y.texels[i];
    if (of) *of += x.texels.size();
  }
  return other;
}

// The wet copies by the leaner program, of which just the runs' texels are drawn again, against the original's, which
// draws all of a copy each time: every level the same to the bit, however the model turns and the rain changes. Large
// ones, as the game's are, and the times of both.
void the_wet_leaner(Gpu& gpu, OurHost& host) {
  struct Kind {
    const char* name;
    uint32_t width, height;  // the texture's: a vehicle's copy has twice of each
    int bake;
    bool relief, skin, vehicle, relief_only;
  };
  constexpr Kind kKinds[] = {{"a gun", 1024, 1024, 0, false, false, false, false},      {"a gun's relief", 1024, 1024, -1, true, false, false, false},
                             {"a long gun, no mesh", 1024, 512, -1, false, false, false, false}, {"a hand", 1024, 1024, -1, false, true, false, false},
                             {"a vehicle", 1024, 1024, 1, false, false, true, false},   {"a vehicle's relief", 2048, 1024, -1, true, false, true, true},
                             {"a large vehicle", 2048, 1024, 1, false, false, true, false}};
  weather_test::WetModel models[2] = {wet_plates(true, 0.5f), wet_plates(false, 4.0f)};
  s::Sky skies[3];  // the original's program, the leaner one, and the leaner one that makes the small levels where a run is
  if (!skies[0].Load(host.device) || !skies[1].Load(host.device) || !skies[2].Load(host.device)) return expect(false, "the leaner wet copies: the sky loads");
  skies[0].SetWetLean(false), skies[1].SetWetLevelsLean(false);
  for (int i = 0; i < 2; ++i) wet_stand(models[i], 0.0f), host.wet_feed(100 + i, models[i]);
  weather_test::WetFrame frames[2];
  for (const double until = host.real_ms() + 1500.0; host.real_ms() < until;) {
    for (int i = 0; i < 2; ++i) host.wet_get(100 + i, frames[i]);
    host.frame([](g::IDeviceContext&) {});
  }
  Parts parts(gpu);
  for (const Kind& kind : kKinds) {
    const std::string what = std::string("the leaner wet copy of ") + kind.name;
    if (kind.bake >= 0 && !frames[kind.bake].place) return expect(false, what + ": the mesh is baked");
    const g::RefCntAutoPtr<g::ITexture> from = wet_picture(host, kind.width, kind.height, kind.relief);
    const uint32_t more = kind.vehicle ? 2 : 1;
    g::RefCntAutoPtr<g::ITexture> to[3];
    for (auto& each : to) each = wet_target(host, kind.width * more, kind.height * more);
    if (!from || !to[0] || !to[1] || !to[2]) return expect(false, what + ": its textures");
    s::Sky::WetKept kept[3];

    uint64_t other = 0, texels = 0;
    float count = 0.6f, show = 1.0f;
    double seconds = 100.0;
    constexpr int kSteps = 160;
    for (int step = 0; step < kSteps; ++step, seconds += 1.0 / 60.0) {
      if (step == 40) count = 0.8f;
      if (step == 80) count = 1.0f;
      if (step == 100) show = 0.7f;
      if (kind.bake >= 0)
        wet_stand(models[kind.bake], (step < 100 ? 0.3f * std::sin(0.11f * float(step)) : 0.002f * float(step))),
            host.wet_feed(100 + kind.bake, models[kind.bake]), host.wet_get(100 + kind.bake, frames[kind.bake]);
      s::Sky::WetSurface surface;
      if (kind.bake >= 0) {
        surface.a = frames[kind.bake].place, surface.b = frames[kind.bake].facing, surface.uv_per_metre = frames[kind.bake].uv_per_metre;
        std::copy(frames[kind.bake].down, frames[kind.bake].down + 3, surface.down);
      }
      surface.eye[3] = kind.vehicle ? 1.0f : 0.0f, surface.weapon = !kind.vehicle, surface.layers[0] = count;
      bool drawn = true;
      for (int k = 0; k < 3; ++k) {
        const int way = (step + k) % 3;
        // The rain gets harder, then it stops at once and comes back at once.
        skies[way].SetLensRain(step < 60 ? 0.5f + 0.005f * float(step) : step < 88 ? 1.0f : step < 92 ? 0.0f : 1.0f);

        host.frame([&](g::IDeviceContext& x) {
          drawn = skies[way].WetCopy(&x, wet_view(from), to[way], count, show, false, seconds, kind.skin, kind.vehicle,
                                     kind.relief_only, &surface, nullptr, nullptr, way ? &kept[way] : nullptr) && drawn;
        });

        parts.frame(step >= 110, way);
      }
      if (!drawn) return expect(false, what + ": it is drawn");
      if (step % 13 != 12 && step + 1 != kSteps && step != 0 && step != 1 && step != 88 && step != 89 && step != 92) continue;
      const uint64_t first = wet_apart(gpu, to[0], to[1], &texels), second = wet_apart(gpu, to[0], to[2], &texels), here = first + second;
      if (first == ~0ull || second == ~0ull) return expect(false, what + ": it is read");
      if (here && !other) std::printf("  step %d: %llu numbers differ, and %llu with the levels by squares\n", step, static_cast<unsigned long long>(first), static_cast<unsigned long long>(second));
      other += here;
    }
    if (Picture asked; skies[1].wet_squares() && read(gpu, skies[1].wet_squares(), asked)) {
      const uint32_t side = kind.bake == 0 ? 4 : 8, across = kind.width * more / side, down = kind.height * more / side;
      uint32_t yes = 0;
      for (uint32_t y = 0; y < down; ++y)
        for (uint32_t x = 0; x < across; ++x) yes += asked.at(x, y)[0] != 0.0f;
      std::printf("%-46s %.1f%% of its squares were drawn last\n", what.c_str(), 100.0 * yes / double(across * down));
    }
    std::printf("%-46s %llu of %llu numbers differ\n", what.c_str(), static_cast<unsigned long long>(other), static_cast<unsigned long long>(texels));
    expect(!other, what + ": the same picture");
    parts.compare(what.c_str(), {"the original's", "the leaner", "levels by squares"});
  }
}

// The list of the wet copies as the game's draws ask for them (../game/wet_copy_set.h), against copies drawn whole by
// the original's program. A copy drawn in parts holds what was there before: when a texture gets other texels, shows
// another model, is another picture or was dry for a while, nothing of the old one may be left.
s::Picture g_skin;  // what a feature draws in the place of the game's texture
void the_wet_copies_change(Gpu& gpu, OurHost& host) {
  constexpr uint32_t kSide = 1024;
  const g::RefCntAutoPtr<g::ITexture> first = wet_picture(host, kSide, kSide, false),
                                      other = wet_picture(host, kSide, kSide, false, 41.0f),
                                      skin = wet_picture(host, kSide, kSide, false, 17.0f),
                                      relief = wet_picture(host, kSide, kSide, true);
  g::RefCntAutoPtr<g::ITexture> texture = wet_picture(host, kSide, kSide, false);  // the game's, whose texels change
  s::Sky ours, theirs;
  if (!first || !other || !skin || !relief || !texture || !ours.Load(host.device) || !theirs.Load(host.device))
    return expect(false, "the wet copies' changes: the sky loads");
  theirs.SetWetLean(false);
  ours.SetLensRain(1.0f), theirs.SetLensRain(1.0f);
  const auto picture_of = [&](g::ITexture* of, uint64_t number) {
    s::Picture p;
    p.image = of->image(), p.view = of->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE)->handle();
    p.format = VK_FORMAT_R8G8B8A8_UNORM, p.width = p.height = kSide, p.levels = of->GetDesc().MipLevels,
    p.number = number;
    return p;
  };
  // (The layer's own textures wait for the shaders in this layout, as the game's do.)
  const auto lie = [&](g::ITexture* of) {
    host.frame([&](g::IDeviceContext& x) {
      x.contents();
      x.use(of, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT);
    });
  };
  const auto fill = [&](g::ITexture* from) {
    host.frame([&](g::IDeviceContext& x) {
      for (uint32_t level = 0; level < from->GetDesc().MipLevels; ++level) {
        g::CopyTextureAttribs c;
        c.pSrcTexture = from, c.pDstTexture = texture, c.SrcMipLevel = c.DstMipLevel = level;
        c.SrcTextureTransitionMode = c.DstTextureTransitionMode = kMove;
        x.CopyTexture(c);
      }
    });
    lie(texture);
  };
  lie(texture), lie(skin);
  g_skin = picture_of(skin, 5);
  s::WetCopySet copies(
      [](VkImageView view, s::Picture& out) { return view == g_skin.view ? (out = g_skin, true) : false; });
  const bf::render::draw::HostTexture key{};  // known by its address alone
  s::WetCopySet::Asked asked{&key, picture_of(texture, 0)};
  weather_test::WetModel models[2] = {wet_plates(true, 0.5f), wet_plates(false, 4.0f)};
  const g::RefCntAutoPtr<g::ITexture> small = wet_target(host, kSide, kSide),
                                      large = wet_target(host, 2 * kSide, 2 * kSide);
  // (A sky makes its noise beside the frames before it draws anything.)
  for (s::Sky* sky : {&ours, &theirs}) {
    bool drawn = false;
    for (const double until = host.real_ms() + 20000.0; !drawn && host.real_ms() < until;) {
      host.frame([&](g::IDeviceContext& x) {
        drawn = sky->WetCopy(&x, wet_view(first), small, 1.0f, 1.0f, false,
                             4999.0, false);
      });
    }
    if (!drawn) return expect(false, "the wet copies' changes: the sky is ready");
  }
  s::WetCopySet::Switches switches;
  switches.plain = true;  // (as the sky begins)
  double now = 5000.0;
  float count = 1.0f, show = 1.0f, angle = 0.0f;
  // Frames as the game has them: the draws ask, the frame ends, the copies are made. Then the copy is looked at.
  const auto play = [&](const char* what, int frames, g::ITexture* from, bool on = true) {
    const std::string name = std::string("the wet copies' changes: ") + what;
    const uint64_t before = copies.made();
    // (Until a frame that made it, for a copy that is not made in each of them: the runs move on.)
    bool made = false;
    for (int i = 0; i < frames || (on && !made && i < frames + 2); ++i) {
      const uint64_t now_made = copies.made();
      weather_test::WetModel& model = models[asked.vehicle];
      wet_stand(model, angle += 0.02f);
      const s::WetCopySet::Given given = copies.ask(asked);
      if (!given.id) return expect(false, name + ": there is a copy");
      if (!asked.relief_map) feed_bake(copies.bake(), given.id, model);
      if (i == 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(400));  // (a new mesh is baked beside the frames)
      copies.present(count, show, on, switches, now += 1.0 / 60.0);
      if (copies.due()) host.frame([&](g::IDeviceContext& x) { copies.make(ours, *host.device, x); });
      made = copies.made() != now_made;
    }
    if (!on) return expect(copies.made() == before, name + ": nothing is made while it is dry");
    s::Sky::WetSurface surface;
    s::WetBake::Baked baked;
    if (copies.bake().get(*host.device, copies.ask(asked).id, baked)) {
      surface.a = baked.place, surface.b = baked.facing, surface.uv_per_metre = baked.uv_per_metre;
      std::copy(baked.down, baked.down + 3, surface.down);
    }
    expect(asked.relief_map || surface.a, name + ": the mesh is known");
    surface.eye[3] = asked.vehicle ? 1.0f : 0.0f, surface.weapon = !asked.vehicle, surface.layers[0] = count;
    g::ITexture* const whole = asked.vehicle ? large : small;
    host.frame([&](g::IDeviceContext& x) {
      theirs.WetCopy(&x, wet_view(from), whole, count, show, false, now,
                     asked.skin, asked.vehicle, asked.relief_map, &surface);
    });
    const uint64_t apart = wet_apart(gpu, whole, copies.made_for(&key));
    std::printf("%-78s %llu numbers differ, %llu copies made\n", name.c_str(), static_cast<unsigned long long>(apart),
                static_cast<unsigned long long>(copies.made() - before));
    expect(!apart, name);
  };
  fill(first);
  play("a gun gets wet", 30, first);
  play("and stays so", 20, first);
  fill(other), copies.load(&key, texture->image(), false);
  play("other texels in the same texture", 3, other);
  play("and later", 20, other);
  fill(first), copies.load(&key, texture->image(), true);
  asked.vehicle = true;
  play("another picture there, and a vehicle shows it", 3, first);
  play("and later", 20, first);
  play("dry for a while", 40, first, false);
  play("and wet again", 3, first);
  count = 0.7f, show = 0.5f;
  play("less water", 3, first);
  ours.SetLensRain(0.0f), theirs.SetLensRain(0.0f);
  play("the rain stops", 12, first);
  ours.SetLensRain(1.0f), theirs.SetLensRain(1.0f);
  asked.picture = g_skin;
  play("a feature's picture in its place", 3, skin);
  play("and later", 20, skin);
  asked.picture = picture_of(texture, 0);
  play("the game's own again", 3, first);
  fill(relief), copies.load(&key, texture->image(), true);
  asked.relief_map = true;
  play("a vehicle's relief there", 3, relief);
  play("and later", 20, relief);
  fill(other), copies.load(&key, texture->image(), true);
  asked.vehicle = asked.relief_map = false;
  play("a gun again", 3, other);
  play("and later", 20, other);
  switches.plain = false;  // (a gun with drops and runs of its own, not just darker)
  ours.SetWeaponWetPlain(false), theirs.SetWeaponWetPlain(false);
  play("a gun with its drops", 3, other);
  play("and later", 20, other);
  fill(first), copies.load(&key, texture->image(), false);
  play("other texels under the drops", 3, first);
  asked.skin = true;
  play("a hand on the same texture", 3, first);
  copies.release();
  // Four vehicles' copies at once: as often as before, but with `in_turns` never more than two of them in one frame. Their
  // smaller levels are made side by side, and those of the last frame are the original's.
  fill(first);
  asked.vehicle = true, asked.skin = asked.relief_map = false;
  const bf::render::draw::HostTexture keys[4]{};
  uint64_t in_all[2] = {};
  for (const bool in_turns : {false, true}) {
    s::WetCopySet several([](VkImageView, s::Picture&) { return false; });
    switches.in_turns = in_turns;
    uint64_t most = 0, last = 0, same = 0;
    for (int i = 0; i < 60; ++i) {
      wet_stand(models[1], angle += 0.02f);
      for (const bf::render::draw::HostTexture& k : keys) {
        asked.texture = &k;
        const s::WetCopySet::Given given = several.ask(asked);
        if (!given.id) return expect(false, "four wet copies: there is each");
        feed_bake(several.bake(), given.id, models[1]);
      }
      if (i == 0) std::this_thread::sleep_for(std::chrono::milliseconds(600));
      several.present(1.0f, 1.0f, true, switches, now += 1.0 / 60.0);
      const uint64_t before = several.made();
      if (several.due()) host.frame([&](g::IDeviceContext& x) { several.make(ours, *host.device, x); });
      last = several.made() - before;
      if (i >= 10) most = std::max(most, last), in_all[in_turns] += last;
      if (i >= 58 && !last) i = 58;  // (until a frame that makes some)
    }
    s::Sky::WetSurface surface;
    s::WetBake::Baked baked;
    asked.texture = &keys[0];
    if (several.bake().get(*host.device, several.ask(asked).id, baked)) {
      surface.a = baked.place, surface.b = baked.facing, surface.uv_per_metre = baked.uv_per_metre;
      std::copy(baked.down, baked.down + 3, surface.down);
    }
    surface.eye[3] = 1.0f, surface.weapon = false, surface.layers[0] = 1.0f;
    host.frame([&](g::IDeviceContext& x) { theirs.WetCopy(&x, wet_view(first), large, 1.0f, 1.0f, false, now, false, true, false, &surface); });
    for (const bf::render::draw::HostTexture& k : keys) same += wet_apart(gpu, large, several.made_for(&k)) == 0;
    std::printf("four wet copies, %s: %llu made in 50 frames, at the most %llu in one; %llu in the last, %llu as the original's\n",
                in_turns ? "in turns" : "together", static_cast<unsigned long long>(in_all[in_turns]), static_cast<unsigned long long>(most),
                static_cast<unsigned long long>(last), static_cast<unsigned long long>(same));
    expect(most == (in_turns ? 2 : 4), in_turns ? "four wet copies: two in a frame when they take turns" : "four wet copies: all in one frame without turns");
    expect(last && same >= last, "four wet copies: those of a frame are the original's in every level");
    several.release();
  }
  expect(in_all[1] + 4 >= in_all[0] && in_all[0] + 4 >= in_all[1], "four wet copies: as often in turns as together");
  // The wetness drifts, as the rain and the hour move it: in steps the copies are the original's within what cannot be seen,
  // and once it stands still they are the same.
  for (const bool vehicle : {false, true}) {
    s::WetCopySet drifting([](VkImageView, s::Picture&) { return false; });
    switches.in_turns = false, switches.in_steps = true;
    s::WetCopySet::Asked drift = asked;
    drift.texture = &keys[0], drift.vehicle = vehicle;
    const g::RefCntAutoPtr<g::ITexture>& whole = vehicle ? large : small;
    float show = 0.80f;
    double off = 0.0, worst = 0.0, last = 1.0;
    int looked = 0;
    for (int i = 0; i < 200; ++i) {
      const s::WetCopySet::Given given = drifting.ask(drift);
      feed_bake(drifting.bake(), given.id, models[vehicle]);
      if (i == 0) std::this_thread::sleep_for(std::chrono::milliseconds(600));
      if (i < 120) show += 0.0002f;
      drifting.present(1.0f, show, true, switches, now += 1.0 / 60.0);
      if (!drifting.due()) continue;
      host.frame([&](g::IDeviceContext& x) { drifting.make(ours, *host.device, x); });
      if (i % 20 < 18 && i < 196) continue;
      s::WetBake::Baked baked;
      s::Sky::WetSurface surface;
      if (drifting.bake().get(*host.device, given.id, baked)) {
        surface.a = baked.place, surface.b = baked.facing, surface.uv_per_metre = baked.uv_per_metre;
        std::copy(baked.down, baked.down + 3, surface.down);
      }
      surface.eye[3] = vehicle ? 1.0f : 0.0f, surface.weapon = !vehicle, surface.layers[0] = 1.0f;
      host.frame([&](g::IDeviceContext& x) { theirs.WetCopy(&x, wet_view(first), whole, 1.0f, show, false, now, false, vehicle, false, &surface); });
      Field a, b;
      if (!host.read(drifting.made_for(&keys[0]), a) || !host.read(whole, b) || a.texels.size() != b.texels.size())
        return expect(false, "a wetness that drifts: it is read");
      double sum = 0.0;
      last = 0.0, ++looked;
      for (size_t t = 0; t < a.texels.size(); ++t) {
        const double d = std::abs(double(a.texels[t]) - b.texels[t]);
        sum += d, last = std::max(last, d);
      }
      off = std::max(off, sum / double(a.texels.size())), worst = std::max(worst, last);
    }
    std::printf("a wetness that drifts, %s: %d pictures, at the most %.5f off in the mean and %.4f at one place; %.4f once it stands still\n",
                vehicle ? "a vehicle" : "a gun", looked, off, worst, last);
    expect(looked > 5 && worst < 2.01 / 255.0, "a wetness that drifts: no colour is two levels off");
    // What a step changes at once, of a texel and of a block of 8 x 8 of them.
    for (const float steps : {256.0f, 128.0f, 64.0f}) {
      s::Sky::WetSurface surface;
      surface.eye[3] = vehicle ? 1.0f : 0.0f, surface.weapon = !vehicle;
      Field at[2];
      for (int i = 0; i < 2; ++i) {
        surface.layers[0] = 1.0f;
        host.frame([&](g::IDeviceContext& x) { theirs.WetCopy(&x, wet_view(first), whole, 1.0f, 0.8f + (i ? 1.0f / steps : 0.0f), false, now, false, vehicle, false, &surface); });
        if (!host.read(whole, at[i])) return expect(false, "a step of the wetness: it is read");
      }
      double most = 0.0, block = 0.0;
      uint64_t two = 0;
      for (uint32_t y = 0; y + 8 <= at[0].height; y += 8)
        for (uint32_t x = 0; x + 8 <= at[0].width; x += 8) {
          double sum = 0.0;
          for (uint32_t t = 0; t < 64; ++t) {
            const size_t n = (size_t(y + t / 8) * at[0].width + x + t % 8) * 4 + 1;
            const double d = std::abs(double(at[0].texels[n]) - at[1].texels[n]);
            most = std::max(most, d), sum += d, two += d > 1.5 / 255.0;
          }
          block = std::max(block, sum / 64.0);
        }
      expect(steps < 256.0f || most < 1.01 / 255.0, "a wetness that drifts: a step moves no colour by more than one level");
      std::printf("  a step of 1/%.0f: a texel changes by %.1f levels at the most, %llu of them by two or more, a block by %.2f\n", steps, most * 255.0, static_cast<unsigned long long>(two), block * 255.0);
    }
    expect(last == 0.0, "a wetness that drifts: the same picture once it stands still");
    drifting.release();
  }
  switches.in_steps = false;
  // A vehicle seen from far: its copy is made less often, and what is missed until the next one is smaller than what can
  // be seen: looked at in blocks of as many texels as a pixel covers there.
  switches.in_turns = false, switches.far_slower = true;
  asked.texture = &keys[0];
  for (const auto& [pixel, least, most, wait] : {std::tuple(0.0f, 58, 62, 2), std::tuple(0.012f, 22, 26, 5), std::tuple(0.05f, 7, 9, 16)}) {
    s::WetCopySet one([](VkImageView, s::Picture&) { return false; });
    asked.pixel = pixel;
    s::Sky::WetSurface surface;
    for (int i = 0; i < 120; ++i) {
      const s::WetCopySet::Given given = one.ask(asked);
      feed_bake(one.bake(), given.id, models[1]);
      if (i == 0) std::this_thread::sleep_for(std::chrono::milliseconds(600));
      one.present(1.0f, 1.0f, true, switches, now += 1.0 / 60.0);
      if (one.due()) host.frame([&](g::IDeviceContext& x) { one.make(ours, *host.device, x); });
      s::WetBake::Baked baked;
      if (i == 119 && one.bake().get(*host.device, given.id, baked)) {
        surface.a = baked.place, surface.b = baked.facing, surface.uv_per_metre = baked.uv_per_metre;
        std::copy(baked.down, baked.down + 3, surface.down);
      }
    }
    surface.eye[3] = 1.0f, surface.weapon = false, surface.layers[0] = 1.0f;
    Field at[2];
    const double then[2] = {now, now + wait / 60.0};
    for (int i = 0; i < 2; ++i) {
      host.frame([&](g::IDeviceContext& x) { theirs.WetCopy(&x, wet_view(first), large, 1.0f, 1.0f, false, then[i], false, true, false, &surface); });
      if (!host.read(large, at[i])) return expect(false, "a wet copy from far: it is read");
    }
    now = then[1];
    const uint32_t block = std::max(1u, uint32_t(pixel * surface.uv_per_metre * float(at[0].width)));
    double sum = 0.0, worst = 0.0;
    uint64_t blocks = 0;
    for (uint32_t y = 0; y + block <= at[0].height; y += block)
      for (uint32_t x = 0; x + block <= at[0].width; x += block, ++blocks) {
        double d = 0.0;
        for (uint32_t j = 0; j < block; ++j)
          for (uint32_t i = 0; i < block; ++i) {
            const size_t t = (size_t(y + j) * at[0].width + x + i) * 4;
            d += at[0].texels[t + 1] - at[1].texels[t + 1];
          }
        d = std::abs(d) / (block * block), sum += d, worst = std::max(worst, d);
      }
    std::printf("a wet copy, a pixel covers %.3f m of it (%u texels; %.2f of the texture a metre): %llu made in 120 frames; what %d frames change of a pixel: %.5f in the mean, %.4f at the most\n",
                pixel, block, surface.uv_per_metre, static_cast<unsigned long long>(one.made()), wait, sum / double(std::max<uint64_t>(blocks, 1)), worst);
    expect(one.made() >= uint64_t(least) && one.made() <= uint64_t(most), "a wet copy from far: made as often as said");
    one.release();
  }
}

// The mean colour of a wet surface's texture, which is asked for when the first gun or vehicle gets wet in a match.
void a_texture_s_mean(OurHost& host) {
  const uint32_t texel = 0xff4080c0;  // (red 0xc0 last in memory: the bytes are r, g, b, a)
  g::TextureDesc d;
  d.Name = "a gun's texture", d.Type = g::RESOURCE_DIM_TEX_2D, d.Width = d.Height = 1, d.Format = g::TEX_FORMAT_RGBA8_UNORM;
  d.Usage = g::USAGE_IMMUTABLE, d.BindFlags = g::BIND_SHADER_RESOURCE;
  g::TextureSubResData bytes{&texel, 4};
  g::TextureData data(&bytes, 1);
  g::RefCntAutoPtr<g::ITexture> texture, back;
  host.device->CreateTexture(d, &data, &texture);
  s::Sky sky;
  host.clock(5000.0);
  if (!texture || !sky.Load(host.device)) return expect(false, "a texture's mean: the sky loads");
  bool asked = false;
  for (const double give_up = host.real_ms() + 120000.0; !asked && host.real_ms() < give_up;)
    host.frame([&](g::IDeviceContext& x) { asked = sky.WetRelief(&x, texture->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE), back); });
  float mean[4] = {};
  host.frame([&](g::IDeviceContext& x) {
    g::MappedTextureSubresource mapped;
    if (back) x.MapTextureSubresource(back, 0, 0, g::MAP_READ, g::MAP_FLAG_NONE, nullptr, mapped);
    if (mapped.pData) std::memcpy(mean, mapped.pData, sizeof(mean));
    if (back) x.UnmapTextureSubresource(back, 0, 0);
  });
  std::printf("a texture's mean: %.4f %.4f %.4f\n", mean[0], mean[1], mean[2]);
  expect(asked && std::fabs(mean[0] - 192.0f / 255.0f) < 0.01f && std::fabs(mean[1] - 128.0f / 255.0f) < 0.01f && std::fabs(mean[2] - 64.0f / 255.0f) < 0.01f,
         "a texture's mean: its colour");
}

// The pipelines made ahead: every program a level's first pictures draw with comes before the variants, also when the
// player's own settings have no sky (a server switches it on), and nothing of what the player switched off.
// `asked`: what the cases asked for. A whole program among them that the list does not have to the letter would keep a
// match's first frame waiting for the driver (four of them did, after the clouds' march had got one more texture).
void the_list_of_pipelines(const std::vector<std::string>& asked) {
  s::WeatherSettings settings;
  settings.reflections = settings.cloud_particles = true;
  const bool beside = ours::only.fog_beside != 0;
  const s::PipelineList on = s::pipeline_recipes(settings, beside);
  // (The haze of a first picture is the leaner program with all of its parts, a variant by its text. The one with the
  // lying snow in it comes right behind the first ones.)
  const auto haze = [](const std::string& r) { return r.find(" sky_fog_lean_ps ") != r.npos && r.find(" SC_FV_SNOW_LYING 0 ") != r.npos && r.find(" SC_FOG_FLAGS ") == r.npos; };
  const auto variant = [&](std::string recipe) {
    constexpr char kBeside[] = " SC_FV_BLENDED 0";
    if (const size_t at = recipe.find(kBeside); at != recipe.npos) recipe.erase(at, sizeof(kBeside) - 1);
    return recipe.find(" SC_") != std::string::npos && !haze(recipe);
  };
  std::string missing;
  for (const std::string& each : asked) {
    if (variant(each) || each.find(" test_") != std::string::npos || std::find(on.recipes.begin(), on.recipes.end(), each) != on.recipes.end())
      continue;
    missing += (missing.empty() ? "" : ", ") + each.substr(0, 48);
  }
  expect(missing.empty(), "the list has every whole program that the cases asked for" + (missing.empty() ? "" : ", but not: " + missing));
  const auto split = on.recipes.begin() + std::ptrdiff_t(on.first);
  expect(on.first && std::none_of(on.recipes.begin(), split, variant), "no variant among the pipelines of the first pictures");
  expect(on.first && haze(on.recipes.front()), "the haze of a first picture is the first of them");
  expect(split != on.recipes.end() && split->find(" sky_fog_ps ") != std::string::npos && !variant(*split) &&
             std::all_of(split + 1, on.recipes.end(), variant),
         "every other whole program is one of them, the haze with the lying snow is the next");
  settings.temperature = -5.0;
  const s::PipelineList cold = s::pipeline_recipes(settings, beside);
  expect(cold.recipes == on.recipes && cold.first == on.first + 1, "where it snows from the start the haze with the lying snow is the last of the first ones");
  settings.temperature = 15.0;
  settings.reflections = settings.weather_particles = settings.fluid_storm = settings.cloud_particles = false;
  settings.night_lamps = settings.night_glow = 0.0, settings.sun_rays = 0, settings.sun_flare = false;
  const s::PipelineList less = s::pipeline_recipes(settings, beside);
  const auto off = [](const std::string& recipe) {  // (Not the sea's pass: the haze reads its heights without reflections too.)
    for (const char* each : {" particles_", " fluid_", " night_", " sun_rays_", " cloud_mass_"})
      if (recipe.find(each) != std::string::npos) return true;
    return false;
  };
  const auto end = less.recipes.begin() + std::ptrdiff_t(less.first);
  const auto whole = [&](const s::PipelineList& list) { return list.recipes.size() - size_t(std::count_if(list.recipes.begin(), list.recipes.end(), variant)); };
  const auto early = std::find_if(less.recipes.begin(), end, off);
  expect(less.first && whole(less) == whole(on) && early == end,
         "what the player switched off is in no hurry" + (early == end ? "" : ", but early is " + early->substr(0, 48)));
  // The haze's variants are asked for by their text: the flags of this player's settings, and no sea where it reflects nothing.
  size_t hazes[2] = {}, seas[2] = {}, wrong = 0, mirrors_fog = 0;
  for (const s::PipelineList* list : {&on, &less})
    for (const std::string& r : list->recipes) {
      const size_t flags = r.find(" SC_FOG_FLAGS ");
      if (flags == r.npos) continue;
      const bool reflects = r.find(" SC_FV_SEA 0 ") == r.npos;
      ++hazes[list == &less], seas[list == &less] += reflects;
      mirrors_fog += std::atoi(r.c_str() + flags + 14) >> 1 & 1;
      // (The count before the parts is right: as many names as it says.)
      const size_t parts = r.find(" SC_"), count = r.rfind(' ', parts - 1) + 1;
      size_t names = 0;
      for (size_t at = parts; at != r.npos; at = r.find(" SC_", at + 1)) ++names;
      wrong += names != size_t(std::atoi(r.c_str() + count));
    }
  expect(hazes[0] && seas[0] && hazes[1] && !seas[1] && !wrong, "a player without the sea's reflection gets variants without it");
  expect(mirrors_fog == (bf::render::features::feature_on("BF_FEATURES_SEA_MIRROR_FOG") ? hazes[0] + hazes[1] : 0),
         "the variants made ahead have the fog on what the sea mirrors, " + std::to_string(mirrors_fog) + " of " + std::to_string(hazes[0] + hazes[1]));
  // Fast clouds and occlusion in half of the size bring the lying snow in half of the pixels: both programs of the split
  // are listed as such a frame asks for them, and nothing else is another one.
  settings.half_snow = true;
  const s::PipelineList half = s::pipeline_recipes(settings, beside);
  size_t split_ones = 0, halved = 0, others = 0;
  bool in_order = half.recipes.size() == less.recipes.size() && half.first == less.first;
  for (size_t i = 0; in_order && i < half.recipes.size(); ++i) {
    std::string r = half.recipes[i];
    constexpr char kHalf[] = " SC_FV_WHOLE_SNOW 0";
    if (r.find(" sky_fog_snow_") == r.npos) {
      others += r != less.recipes[i];
      continue;
    }
    ++split_ones;
    const size_t at = r.find(kHalf), after = at == r.npos ? at : at + sizeof(kHalf) - 1;
    if (at == r.npos) continue;
    halved += r.compare(after, 14, " SC_FOG_FLAGS ") == 0 || r.compare(after, 17, " SC_FV_BLENDED 0 ") == 0;
    r.erase(at, sizeof(kHalf) - 1);
    const size_t parts = r.find(" SC_"), count = r.rfind(' ', parts - 1) + 1;
    r.replace(count, parts - count, std::to_string(std::atoi(r.c_str() + count) - 1));
    others += r != less.recipes[i];
  }
  expect(in_order && split_ones && halved == split_ones && !others, "the lying snow in half of the pixels is made ahead for a weak PC, " + std::to_string(halved) + " of " + std::to_string(split_ones));
}

}  // namespace

// What the program's list of pipelines takes to make on so many threads. The driver keeps a store of its own: the times
// are those of a first start only with --first (common.cpp, MakeShader).
// With one thread each pipeline has its own time, and the processor's: on a busy PC most of the time is waiting.
void pipeline_times(Gpu& gpu, uint32_t threads) {
  s::WeatherSettings settings;
  settings.sky = settings.reflections = true;
  const s::PipelineList list = s::pipeline_recipes(settings);
  struct Took {
    double ms = 0.0, processor = 0.0;
  };
  std::vector<Took> took(list.recipes.size());
  const auto begin = std::chrono::steady_clock::now();
  const auto so_far = [&] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count(); };
  const double processor_begin = processor_ms();
  std::atomic<size_t> next{0}, first_left{list.first};
  std::atomic<double> first{0.0};
  const auto make = [&] {
    for (size_t i; (i = next++) < took.size();) {
      const double ms = so_far(), processor = processor_ms();
      g::RefCntAutoPtr<g::IPipelineState> one;
      gpu.gfx.CreatePipelineState(list.recipes[i], [&](const char* name) { return s::MakeShader(&gpu.gfx, name); }, &one);
      took[i] = {so_far() - ms, processor_ms() - processor};
      if (i < list.first && !--first_left) first = so_far();
    }
  };
  std::vector<std::thread> workers;
  for (uint32_t i = 0; i < threads; ++i) workers.emplace_back(make);
  for (std::thread& worker : workers) worker.join();
  const double all = so_far(), processor_all = processor_ms() - processor_begin;
  if (threads == 1) {
    std::vector<size_t> order(took.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return took[a].processor > took[b].processor; });
    std::printf("  its place and its time, and the processor's\n");
    for (size_t i = 0; i < order.size() && i < 24; ++i) {
      const Took& t = took[order[i]];
      std::printf("%4zu %8.1f ms %8.1f  %.60s\n", order[i], t.ms, t.processor, list.recipes[order[i]].c_str());
    }
  }
  std::printf("%zu pipelines on %u threads: the first %zu in %.0f ms, all in %.0f ms, %.0f of the processor's\n", took.size(),
              threads, list.first, first.load(), all, processor_all);
}

// The sky, its clouds and haze, the rain, the snow and the night with a driver whose memory is full, from the start or from
// some frame on. A pass may leave its part out. It never ends the program or the card, draws nothing without its things, and
// leaves no texel that is no number: one of them would go through the light's mean and the bloom into every picture after it.
struct RefusingHost : OurHost {
  RefusingHost(Gpu& gpu, uint32_t part) : OurHost(gpu), part_(part) {}
  void begin(int from) { from_ = from, clocks_ = 0; }
  void clock(double seconds) override { ++clocks_, OurHost::clock(seconds); }  // (once before a case, then once a frame)
  bool frame(const std::function<void(g::IDeviceContext&)>& record) override {
    g_refuse = clocks_ > from_ ? part_ : 0;
    const bool good = OurHost::frame(record);
    g_refuse = 0;
    expect(good, "every submit is taken, and the card is there after it");
    return good;
  }
  // (Its clock is a fast one: a first picture that never comes is waited for four seconds, not two minutes.)
  double real_ms() override { return 30.0 * OurHost::real_ms(); }

 private:
  const uint32_t part_;
  int from_ = 0, clocks_ = 0;
};
void refuse_it(Gpu& gpu, uint32_t seed, OurOptions options, const std::string& only) {
  watch(gpu.device->fn, seed);
  RefusingHost host(gpu, g_refuse.exchange(0));  // (what the test itself makes is there)
  options.width = 640, options.height = 360, options.frames = 16, options.full = seed % 2 != 0;
  Pictures pictures(host, options.width, options.height);
  const std::vector<Case>& all = cases();
  std::mt19937 random(seed);
  int drawn = 0, left = 0;
  for (size_t i = only.empty() ? seed % 8 : 0; i < all.size() && !gpu.device->lost(); i += only.empty() ? 8 : 1) {
    const Case& c = all[i];
    if (c.changing || (!only.empty() && !among(only, c.name))) continue;
    // From the start, from the first frame after the sky's own picture on, when all else is made, or later.
    const uint32_t kind = random() % 8, later = random() % 14;
    const int from = kind < 1 ? 0 : kind < 6 ? 1 : 2 + int(later);
    const uint64_t refused = g_refused, draws = g_recorded.draws;
    host.begin(from);
    const OurResult r = run(host, pictures, c, options);
    ++(r.ok ? drawn : left);
    std::printf("%-16s from frame %2d: %s, %llu calls refused, %llu draws\n", c.name, from, r.ok ? "drawn" : "left ",
                static_cast<unsigned long long>(g_refused - refused), static_cast<unsigned long long>(g_recorded.draws - draws));
    for (int p = 0; p < kPictures; ++p) {
      const std::vector<float>& texels = r.after[p].texels;
      const auto bad = std::count_if(texels.begin(), texels.end(), [](float f) { return !(std::fabs(f) < 60000.0f); });
      expect(!bad, std::string(c.name) + " " + kPassNames[p] + ": " + std::to_string(bad) + " numbers of the picture are none");
    }
  }
  std::printf("%d cases drawn, %d left\n", drawn, left);
  expect(!g_recorded.without, "no draw runs without its things (" + std::to_string(g_recorded.without) + " did)");
}

int main(int argc, char** argv) {
  const Options harness = bf::render::weather::test::options(argc, argv);
  std::string reference, only, without, pictures_to, fields_to, recipes_to;
  OurOptions options;
  bool shadow = false, by_clock = false, steps = false;
  bool reach = false, lean = false, lens = false, kinds = false, air = false, wet = false, volume = false, beside = false, times = false, log = false,
       stop = false, each_part = false, damp = false, snow_comes = false, turns = false, points = false, half = false, mirror = false, half_haze = false;
  uint32_t pipelines = 0, refuse = 0, seed = 0;
  for (size_t i = 0; i < harness.rest.size(); ++i) {
    const std::string& a = harness.rest[i];
    const bool more = i + 1 < harness.rest.size();
    if (a == "--reference" && more) reference = harness.rest[++i];
    else if (a == "--case" && more) only = harness.rest[++i];
    else if (a == "--not" && more) without = harness.rest[++i];
    else if (a == "--pictures" && more) pictures_to = harness.rest[++i];
    else if (a == "--fields" && more) fields_to = harness.rest[++i];
    else if (a == "--size" && i + 2 < harness.rest.size()) options.width = std::atoi(harness.rest[i + 1].c_str()), options.height = std::atoi(harness.rest[i + 2].c_str()), i += 2;
    else if (a == "--recipes" && more) recipes_to = harness.rest[++i];
    else if (a == "--times") times = true;
    else if (a == "--parts") times = each_part = true;
    else if (a == "--by-turns") times = turns = true;
    else if (a == "--points") points = true;
    else if (a == "--pipelines") pipelines = more ? uint32_t(std::atoi(harness.rest[++i].c_str())) : 1;
#ifdef _WIN32
    else if (a == "--first") _putenv_s("BF_SKY_FIRST_START", "1");
#endif
    else if (a == "--stop") stop = true;
    else if (a == "--snow-comes") snow_comes = true;
    else if (a == "--reach") reach = true;
    else if (a == "--lean") lean = true;
    else if (a == "--volume") volume = true;
    else if (a == "--shadow") shadow = true;
    else if (a == "--shadow-slow") shadow = shadow_slow = true;
    else if (a == "--by-clock") by_clock = true;
    else if (a == "--light-slow") by_clock = light_slow = true;
    else if (a == "--low-sun") low_sun = true;
    else if (a == "--steps") by_clock = steps = true;
    else if (a == "--storm-half") by_clock = steps = storm_half = true;
    else if (a == "--haze-steps") by_clock = steps = haze_steps = true;
    else if (a == "--haze-look") low_sun = haze_look = true;
    else if (a == "--shafts-look") low_sun = haze_look = shafts_look = true;
    else if (a == "--rate" && more) steps_rate = std::atoi(harness.rest[++i].c_str());
    else if (a == "--beside") beside = true;
    else if (a == "--haze-beside") ours::only.fog_beside = 1;
    else if (a == "--lens") lens = true;
    else if (a == "--air") air = true;
    else if (a == "--kinds") kinds = true;
    else if (a == "--wet") wet = true;
    else if (a == "--original-fog") options.lean = false;
    else if (a == "--original-lens") ours::only.original_lens = true;
    else if (a == "--half-snow") ours::only.half_snow = true;
    else if (a == "--half") half = true;
    else if (a == "--half-haze") half_haze = true;
    else if (a == "--mirror") mirror = true;
    else if (a == "--lens-beside") ours::only.lens_beside = true;
    else if (a == "--by-kind") ours::only.by_kind = true;
    else if (a == "--without-map") options.reach = false;
    else if (a == "--damp") damp = true;
    else if (a == "--refuse" && more) refuse = uint32_t(std::atoi(harness.rest[++i].c_str()));
    else if (a == "--seed" && more) seed = uint32_t(std::atoi(harness.rest[++i].c_str()));
    else if (a == "--variants") options.full = false, options.wait = true;
    else if (a == "--log") log = true;
    else return std::printf("unknown argument %s\n", a.c_str()), 2;
  }
  s::set_log_sink(log ? [](s::LogLevel, const char* line) { std::printf("  %s\n", line); }
                      : [](s::LogLevel level, const char* line) { if (level != s::LogLevel::kInfo) std::printf("  %s\n", line); });
  if (refuse) return with_refusing_drivers(argv[0], refuse, only.empty() ? "--no-validation" : "--case", only) != 0;
  if (times) options.full = false, options.still = true, options.frames = 240, options.timed = 160, options.settle = 4.0;
  if (turns) options.wait = true, options.frames = 840, options.timed = 720, options.settle = 7.0;
  Gpu gpu;
  if (!gpu.create(harness)) return 1;
  if (pipelines) return pipeline_times(gpu, pipelines), 0;
  if (seed) return refuse_it(gpu, seed, options, only), gpu.finish();
  {
    OurHost host(gpu);
    Pictures pictures(host, options.width, options.height);
    std::unique_ptr<Parts> parts;
    if (each_part) {
      parts = std::make_unique<Parts>(gpu);
      options.on_frame = [&](bool timed) { parts->frame(timed); };
    }
    const auto theirs = times_of(reference + "/reference_times.txt");
    double ours_all = 0, theirs_all = 0;
    const bool whole = !shadow && !by_clock && !low_sun && !stop && !times && !reach && !lean && !lens && !kinds && !air && !wet && !volume && !beside && !points && !half && !half_haze && !mirror && only.empty();
    if (snow_comes || whole) {
      it_begins_to_snow(gpu, host, pictures, options.width, options.height);
      an_effect_comes_on(gpu);
      a_texture_s_mean(host);
    }
    if (whole && !snow_comes) {  // (each with skies of its own: the cases below draw what they draw without it)
      the_wet_leaner(gpu, host);
      the_wet_copies_change(gpu, host);
    }
    if (turns) by_turns(gpu, host, pictures, options, !only.empty() ? only : half ? "snow,blizzard" : "day,storm", half, half_haze);
    if (reach) the_clouds_reach(host, pictures, options, only);
    if ((reach || whole) && only.empty()) a_clear_sky(host, pictures, options);
    if (lean) the_fog_leaner(host, pictures, options, only);
    if (lens) the_lens_leaner(host, pictures, options, only);
    if (half && !turns) half_the_snow(host, pictures, options, only, pictures_to), half_the_snow_turning(host, pictures, options, only);
    if (half_haze && !turns) half_the_snow(host, pictures, options, only, pictures_to, true);
    if (mirror) the_sea_mirrors_fog(host, pictures, options, only, pictures_to);
    if (mirror) the_calm_sea(host, pictures, options, only);
    if (air) the_air_leaner(gpu, host);
    if (wet) the_wet_leaner(gpu, host);
    if (wet || (lean && (only.empty() || among(only, "wet")))) the_wet_copies_change(gpu, host);
    if (shadow) the_shadow_evenly(host, pictures, options, only);
    if (by_clock && !steps) the_small_things_by_clock(host, pictures, options, only);
    if (low_sun && !by_clock) a_low_sun(host, pictures, options, only, pictures_to);
    if (by_clock) no_steps_by_clock(host, pictures, options, only);
    if (shadow) the_shadow_in_steps(host, pictures, options), the_shadow_in_flight(host, pictures, options, pictures_to);
    if (volume) the_volume_leaner(gpu, host, pictures, options, only);
    if (beside) the_haze_beside(gpu, host, pictures, options, only);
    if (lean && (only.empty() || among(only, "falls"))) the_fall_leaner(gpu, host);
    if (kinds) the_fall_by_kind(host, pictures, options, only);
    if (points || (lean && only.empty())) points_on_the_snow(host, pictures, options, points ? only : "");
    if (lean && (only.empty() || among(only, "dries"))) the_ground_dries(host, pictures, options.width, options.height);
    for (const Case& c : cases()) {
      if (shadow || by_clock || low_sun || stop || snow_comes || turns || points || reach || lean || lens || kinds || air || wet || volume || beside || half || half_haze || mirror ||
          !wanted(c, only, without, times))
        continue;
      Case here = c;
      if (damp && c.ground_wet < 0.0f) here.ground_wet = 0.00195f;
      // (What the frames whose times are taken needed of passes and barriers.)
      g::IRenderDevice::Stats before = gpu.gfx.stats, needed{};
      uint32_t counted = 0;
      if (times && !each_part)
        options.on_frame = [&](bool timed) {
          const auto& s = gpu.gfx.stats;
          if (timed) needed.passes += s.passes - before.passes, needed.draws += s.draws - before.draws, needed.dispatches += s.dispatches - before.dispatches, needed.barrier_calls += s.barrier_calls - before.barrier_calls, needed.barriers += s.barriers - before.barriers, ++counted;
          before = s;
        };
      const OurResult r = run(host, pictures, here, options);
      if (counted)
        std::printf("%-20s a frame: %.1f passes, %.1f draws, %.1f dispatches, %.1f times barriers, %.1f of them\n", c.name,
                    double(needed.passes) / counted, double(needed.draws) / counted, double(needed.dispatches) / counted,
                    double(needed.barrier_calls) / counted, double(needed.barriers) / counted);
      expect(r.ok, std::string(c.name) + ": the sky draws");
      if (!r.ok) continue;
      if (!fields_to.empty()) write_fields(fields_to, c, r);
      if (each_part) {
        parts->print(c.name);
        continue;
      }
      if (times) {
        for (int p = 0; p < kPasses; ++p) {
          if (r.gpu_ms[p].empty()) continue;
          const std::string what = std::string(c.name) + " " + kPassNames[p];
          const double gpu_ms = undisturbed(r.gpu_ms[p]), cpu_ms = undisturbed(r.cpu_ms[p]);
          const auto it = theirs.find(what);
          expect(it != theirs.end(), what + ": the reference's times are there");
          if (it == theirs.end()) continue;
          std::printf("%-20s gpu %7.3f ms, reference %7.3f ms   cpu %6.3f ms, reference %6.3f ms\n", what.c_str(), gpu_ms,
                      it->second.first, cpu_ms, it->second.second);
          ours_all += gpu_ms, theirs_all += it->second.first;
        }
        continue;
      }
      // A picture's texel counts as different from 0.02 on, a field's from a fiftieth of the field's own size on.
      auto check = [&](const std::string& name, const Field& field, bool picture) {
        const std::string what = std::string(c.name) + " " + name;
        bf::render::weather::test::Picture mine, other;
        mine.width = field.width, mine.height = field.height, mine.texels = field.texels;
        if (!load(reference + "/" + file_name(c, name), other) || other.width != mine.width || other.height != mine.height) {
          expect(false, what + ": the reference's picture is there");
          return;
        }
        // The bits of the channels: a picture's three, all of a field's.
        const uint32_t channels = picture ? 7 : 15;
        const double scale = compare(mine, mine, channels, 1.0f).scale;
        const float limit = picture ? 0.02f : float(std::max(0.02 * scale, 1e-6));
        const Difference d = compare(mine, other, channels, limit);
        const double share = d.texels ? double(d.over) / double(d.texels) : 1.0;
        std::printf("%-24s mean %.6f of %.4f, worst %.4f at %u %u, over the limit: %.3f%%\n", what.c_str(), d.mean, d.scale,
                    d.worst, d.worst_x, d.worst_y, share * 100.0);
        double most_mean = 0.002 * std::max(d.scale, picture ? 0.05 : 1e-6), most_share = 0.005;
        for (const Scatter& own : kScatters) {
          if (!c.changing || name != own.name) continue;
          most_mean = std::max(most_mean, 1.5 * own.mean), most_share = std::max(most_share, 1.5 * own.share);
          std::printf("%-24s mean %.6f, over the limit: %.3f%%\n", "  two runs of one program", own.mean, own.share * 100.0);
        }
        expect(d.scale > 0.0, what + ": there is something in it");
        expect(d.mean <= most_mean, what + ": it is the reference's (its mean)");
        expect(share <= most_share, what + ": it is the reference's (its texels)");
        if (!pictures_to.empty()) {
          const float gain = float(0.18 / std::max(d.scale, 1e-3)) * 1.5f;
          const std::string stem = pictures_to + "/" + c.name + "_" + name;
          write_ppm(stem + "_ours.ppm", mine, gain, true);
          write_ppm(stem + "_reference.ppm", other, gain, true);
          bf::render::weather::test::Picture off = mine;
          for (size_t i = 0; i < off.texels.size(); ++i) off.texels[i] = std::fabs(mine.texels[i] - other.texels[i]);
          write_ppm(stem + "_difference.ppm", off, gain * 20.0f, true);
        }
      };
      for (int p = 0; p < kPictures; ++p)
        if (!r.after[p].texels.empty()) check(kPassNames[p], r.after[p], true);
      for (const auto& [name, field] : r.fields) {
        if (name == WetCopies::kControls) controls(field);
        else check(name, field, name.starts_with("round") || name.starts_with("at_"));
      }
      if (c.changing) expect(r.grown_mb < 16.0, std::string(c.name) + ": the second round of its weather holds no more memory than the first");
    }
    if (stop || (!shadow && !half_haze && !by_clock && !times && !reach && !points && !half && !snow_comes && !air && !volume && !beside && only.empty())) {
      s::SetSkyDate(0, 19.3f, 12.0);  // (the last case may have had a day of its own)
      the_seas_gleam();
      the_effects_light();
      the_hours_on_arran();
      light_after_stops(host, pictures, options.width, options.height);
      // (Snow of the cases before is remembered by the program. The game forgets it as a map loads, ClearGroundWeather.)
      s::only.inputs = [](s::Sky::Inputs& in) { in.ground_clears = 1; };
      for (const Case& c : cases())
        if (!std::strcmp(c.name, "day")) run(host, pictures, c, options);
      s::only.inputs = nullptr;
      a_level_loads();
      the_list_of_pipelines(gpu.gfx.asked());
    }
    if (times && !each_part && !turns) {
      std::printf("all passes of all cases: gpu %.2f ms, reference %.2f ms\n", ours_all, theirs_all);
      expect(ours_all <= theirs_all * 1.05, "the passes together take no more of the GPU than the reference's");
    }
  }
  if (std::FILE* out = recipes_to.empty() ? nullptr : std::fopen(recipes_to.c_str(), "ab")) {
    for (const std::string& recipe : gpu.gfx.asked()) std::fprintf(out, "weather recipe\t%s\n", recipe.c_str());
    std::fclose(out);
  }
  s::set_log_sink(nullptr);
  return gpu.finish();
}
