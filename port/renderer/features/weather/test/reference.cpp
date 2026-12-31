// The reference of the sky's comparison (docs/r2d/sky.md): NativeXRenderer's own sky.cpp on DiligentCore, from the
// finished build of Reborn 0.4.8.14, drawing the frames of sky_run.h and writing its pictures and GPU times to files.
// A test program only: nothing of it is part of the port's program. run.py compiles and links it with the flags of
// that build.
//
// Usage: bf_weather_reference --out FOLDER --shaders FOLDER [--case NAME | --not NAME] [--size W H] [--times] [--variants]
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

#include "EngineFactoryVk.h"

#include "christmas_look.h"
#include "cloud_mass.h"
#include "fluid.h"
#include "glsl.h"
#include "ground_fog.h"
#include "night.h"
#include "particles.h"
#include "sky.h"
#include "sun_rays.h"
#include "wet_bake.h"
#include <rex/cvar.h>

#include "full_power.h"  // (after them: windows.h takes the names near and far)
#include <psapi.h>

namespace g = Diligent;
namespace s = native_x_renderer;
using Room = native_x_renderer::NightRoom;
using Disco = native_x_renderer::Disco;

#include "sky_run.h"

REXCVAR_DECLARE(double, native_x_renderer_water_level);  // sky.cpp has it
extern "C" long long held_clock;  // reference_clock.cpp: the steady clock of the renderer's code

// What sky.cpp takes from renderer.cpp, which this program leaves out: the sections of the GPU's time, and where the
// lightning's strikes are placed (renderer.cpp's LatchParityPlace and ParityStrikeAt, written again: from the view that
// first saw the strike, by its bearing and distance, at the clouds' base. It keeps the places of four strikes, and a new
// one takes the oldest one's: the cases of a run share them, so that rule shows here too).
namespace native_x_renderer::renderer {
void SkySectionBegin(int) {}
void SkySectionEnd(int) {}
struct {
  bool known = false;
  float eye[3] = {}, forward[3] = {}, base = 0.0f;
  struct {
    double start = -1.0;
    float xyz[3] = {};
  } places[4];
} g_test_strikes;
void PlaceTestStrike(const WsParityStrike& st, float out[3]) {
  auto& v = g_test_strikes;
  auto* place = std::find_if(std::begin(v.places), std::end(v.places), [&](const auto& p) { return p.start == st.start; });
  if (place == std::end(v.places)) {
    const float heading = std::atan2(v.forward[0], v.forward[2]) + st.bearing * 3.14159265f / 180.0f;
    place = std::min_element(std::begin(v.places), std::end(v.places), [](const auto& a, const auto& b) { return a.start < b.start; });
    place->start = st.start;
    place->xyz[0] = v.eye[0] + std::sin(heading) * st.distance, place->xyz[1] = v.base;
    place->xyz[2] = v.eye[2] + std::cos(heading) * st.distance;
  }
  std::copy(place->xyz, place->xyz + 3, out);
}
bool ParityStrikeAt(const WsParityStrike& st, float place[3], float eye[3]) {
  if (!g_test_strikes.known) return false;
  PlaceTestStrike(st, place);
  std::copy(g_test_strikes.eye, g_test_strikes.eye + 3, eye);
  return true;
}
}  // namespace native_x_renderer::renderer
// And from native_x_renderer.cpp, which would bring in all of it: what the game's sounds are told.
namespace native_x_renderer {
void NoteEyeCovered(bool) {}
void NoteRainHere(float, float) {}
void NoteWindHere(float, float) {}
int g_test_flashes = 0;
int FlashLevel() { return g_test_flashes; }
std::atomic<bool> g_frame_dump_now{false};
bool BossQuaking(float*, double*, double*) { return false; }
}  // namespace native_x_renderer

namespace {

using namespace weather_test;

float half_to_float(uint16_t half) {
  const uint32_t sign = uint32_t(half & 0x8000u) << 16;
  uint32_t exponent = (half >> 10) & 31u, fraction = half & 1023u, bits = sign;
  if (exponent == 31) {
    bits = sign | 0x7F800000u | (fraction << 13);
  } else if (exponent) {
    bits = sign | ((exponent + 112u) << 23) | (fraction << 13);
  } else if (fraction) {
    exponent = 113;
    while (!(fraction & 1024u)) fraction <<= 1, --exponent;
    bits = sign | (exponent << 23) | ((fraction & 1023u) << 13);
  }
  float out;
  std::memcpy(&out, &bits, 4);
  return out;
}

struct ReferenceHost : Host {
  g::RefCntAutoPtr<g::IRenderDevice> render_device;
  g::RefCntAutoPtr<g::IDeviceContext> context;
  g::RefCntAutoPtr<g::ITexture> staging;
  std::string shaders;  // the folder of the test's own

  bool create() {
    g::IEngineFactoryVk* factory = g::GetEngineFactoryVk();
    factory->SetMessageCallback([](g::DEBUG_MESSAGE_SEVERITY severity, const char* text, const char*, const char*, int) {
      if (severity >= g::DEBUG_MESSAGE_SEVERITY_WARNING) std::printf("diligent: %s\n", text);
    });
    // As its device.cpp makes it.
    g::EngineVkCreateInfo info;
    info.EnableValidation = false;
    info.Features.IndependentBlend = g::DEVICE_FEATURE_STATE_ENABLED;
    info.Features.DepthClamp = g::DEVICE_FEATURE_STATE_OPTIONAL;
    info.Features.DepthBiasClamp = g::DEVICE_FEATURE_STATE_OPTIONAL;
    info.Features.TextureCompressionBC = g::DEVICE_FEATURE_STATE_OPTIONAL;
    info.Features.OcclusionQueries = g::DEVICE_FEATURE_STATE_OPTIONAL;
    info.Features.DurationQueries = g::DEVICE_FEATURE_STATE_OPTIONAL;
    info.QueryPoolSizes[g::QUERY_TYPE_DURATION] = 512;
    info.Features.NativeFence = g::DEVICE_FEATURE_STATE_OPTIONAL;
    info.Features.AsyncShaderCompilation = g::DEVICE_FEATURE_STATE_OPTIONAL;
    info.DynamicHeapSize = 64u << 20;
    info.DynamicHeapPageSize = 1 << 20;
    g::IDeviceContext* contexts[1] = {};
    factory->CreateDeviceAndContextsVk(info, &render_device, contexts);
    context.Attach(contexts[0]);
    device = render_device;
    if (!device || !context) return false;
    std::printf("device: %s\n", device->GetAdapterInfo().Description);
    return true;
  }
  bool frame(const std::function<void(g::IDeviceContext&)>& record) override {
    record(*context);
    context->Flush();
    if (wait) context->WaitForIdle();
    context->FinishFrame();
    device->ReleaseStaleResources();
    return true;
  }
  bool read(g::ITexture* texture, Field& out) override {
    const g::TextureDesc from = texture->GetDesc();
    if (!staging || staging->GetDesc().Width != from.Width || staging->GetDesc().Height != from.Height ||
        staging->GetDesc().Format != from.Format) {
      g::TextureDesc d;
      d.Name = "read back", d.Type = g::RESOURCE_DIM_TEX_2D, d.Width = from.Width, d.Height = from.Height;
      d.Format = from.Format, d.Usage = g::USAGE_STAGING, d.CPUAccessFlags = g::CPU_ACCESS_READ;
      staging.Release();
      device->CreateTexture(d, nullptr, &staging);
    }
    frame([&](g::IDeviceContext& x) {
      g::CopyTextureAttribs copy(texture, kMove, staging, kMove);
      x.CopyTexture(copy);
    });
    g::MappedTextureSubresource mapped;
    context->MapTextureSubresource(staging, 0, 0, g::MAP_READ, g::MAP_FLAG_DO_NOT_WAIT, nullptr, mapped);
    if (!mapped.pData) return false;
    const bool half = from.Format == g::TEX_FORMAT_RGBA16_FLOAT || from.Format == g::TEX_FORMAT_R16_FLOAT;
    const bool bytes = from.Format == g::TEX_FORMAT_RGBA8_UNORM || from.Format == g::TEX_FORMAT_RGBA8_UNORM_SRGB;
    const uint32_t channels = from.Format == g::TEX_FORMAT_R16_FLOAT || from.Format == g::TEX_FORMAT_R32_FLOAT ? 1 : 4;
    out.width = from.Width, out.height = from.Height;
    out.texels.assign(size_t(from.Width) * from.Height * 4, 0.0f);
    for (uint32_t y = 0; y < from.Height; ++y) {
      const auto* row = static_cast<const uint8_t*>(mapped.pData) + y * mapped.Stride;
      for (uint32_t i = 0; i < from.Width; ++i) {
        float* texel = &out.texels[(size_t(y) * from.Width + i) * 4];
        texel[3] = 1.0f;
        for (uint32_t k = 0; k < channels; ++k)
          texel[k] = bytes ? float(row[i * channels + k]) / 255.0f
                     : half ? half_to_float(reinterpret_cast<const uint16_t*>(row)[i * channels + k])
                            : reinterpret_cast<const float*>(row)[i * channels + k];
      }
    }
    context->UnmapTextureSubresource(staging, 0, 0);
    return true;
  }
  g::RefCntAutoPtr<g::IShader> shader(const char* name, g::SHADER_TYPE type) override {
    const bool vertex = type == g::SHADER_TYPE_VERTEX;
    std::ifstream in(shaders + "/" + name + (vertex ? ".vert.glsl" : ".frag.glsl"), std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    const std::vector<uint32_t> code =
        s::CompileGlsl(vertex ? s::GlslStage::kVertex : s::GlslStage::kPixel, text.str(), name);
    g::ShaderCreateInfo info;
    info.Desc.Name = name, info.Desc.ShaderType = type;
    info.ByteCode = code.data(), info.ByteCodeSize = code.size() * 4;
    g::RefCntAutoPtr<g::IShader> out;
    if (!code.empty()) device->CreateShader(info, &out);
    return out;
  }
  void strike_view(const float eye[3], const float forward[3], float base) override {
    auto& v = s::renderer::g_test_strikes;
    v.known = true, v.base = base;
    std::copy(eye, eye + 3, v.eye), std::copy(forward, forward + 3, v.forward);
  }
  void place_strike(const WsParityStrike& strike, float out[3]) override { s::renderer::PlaceTestStrike(strike, out); }
  void flashes(int level) override { s::g_test_flashes = level; }
  void water(double level) override { REXCVAR_SET(native_x_renderer_water_level, level); }
  void clock(double seconds) override { held_clock = std::llround(seconds * 1e7); }
  double real_ms() override {
    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    return double(now.QuadPart) * 1000.0 / double(frequency.QuadPart);
  }
  double held_mb() override {
    PROCESS_MEMORY_COUNTERS_EX held = {};
    K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&held), sizeof(held));
    return double(held.PrivateUsage) / double(1 << 20);
  }
  // Its bakes are known by the texture they are for.
  g::ITextureView* wet_key(int bake) {
    g::RefCntAutoPtr<g::ITexture>& texture = wet_keys[size_t(bake)];
    if (!texture) {
      g::TextureDesc d;
      d.Name = "a bake's texture", d.Type = g::RESOURCE_DIM_TEX_2D, d.Width = d.Height = 4;
      d.Format = g::TEX_FORMAT_RGBA8_UNORM, d.BindFlags = g::BIND_SHADER_RESOURCE;
      device->CreateTexture(d, nullptr, &texture);
    }
    return texture->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE);
  }
  void wet_feed(int bake, const WetModel& m) override {
    s::WetBakeDraw d;
    d.texture = wet_key(bake);
    d.vertices = m.vertices.data(), d.vertex_bytes = uint32_t(m.vertices.size()), d.stride_bytes = m.stride;
    d.position = m.position, d.uv = m.uv, d.bone = m.bone, d.position_half = m.position_half, d.uv_32 = m.uv_32;
    d.vertex_address = d.index_address = uint32_t(m.vertices.size());
    d.indices = m.indices.data(), d.index_count = m.count, d.index_32 = m.index_32, d.primitive = m.primitive;
    d.vs_constants = m.constants.data(), d.weapon = m.weapon, d.world_register = m.world_register;
    s::WetBakeFeed(d);
  }
  bool wet_get(int bake, WetFrame& out) override {
    return s::WetBakeGet(device, wet_key(bake), &out.place, &out.facing, out.down, &out.uv_per_metre);
  }
  g::RefCntAutoPtr<g::ITexture> wet_keys[2];
  g::ITexture* white_grass(g::ITextureView* from, bool, int sixteenths) override {
    // Its white follows the snow over four seconds of its clock: a step of a sixteenth each time.
    s::SnowGrassStep(0.0f, true);
    for (int i = 0; i < 40 && std::lround(s::SnowGrassWhite() * 16.0f) != sixteenths; ++i) {
      held_clock += 2500000;
      s::SnowGrassStep(float(sixteenths) / 16.0f, true);
    }
    for (int i = 0; i < 2; ++i) {
      ++grass_frame;
      g::IDeviceObject* const view = s::ChristmasRecolourView(from, s::kSnowGrassPlant, grass_frame, 1);
      if (i) return view == from ? nullptr : static_cast<g::ITextureView*>(view)->GetTexture();
      frame([&](g::IDeviceContext& x) { s::ChristmasRecolourMake(device, &x, grass_frame); });
    }
    return nullptr;
  }
  uint64_t grass_frame = 0;
};

// The time a pass takes when nothing else uses the GPU: other programs only add to it, so the fastest tenth is taken.
double undisturbed(std::vector<double> v) {
  if (v.empty()) return 0.0;
  std::sort(v.begin(), v.end());
  return v[v.size() / 10];
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  bf::render::weather::test::ask_for_full_power();
  std::string folder, only, without, shaders;
  RunOptions options;
  bool times = false;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--out") && i + 1 < argc) folder = argv[++i];
    else if (!std::strcmp(argv[i], "--shaders") && i + 1 < argc) shaders = argv[++i];
    else if (!std::strcmp(argv[i], "--case") && i + 1 < argc) only = argv[++i];
    else if (!std::strcmp(argv[i], "--not") && i + 1 < argc) without = argv[++i];
    else if (!std::strcmp(argv[i], "--size") && i + 2 < argc) options.width = std::atoi(argv[i + 1]), options.height = std::atoi(argv[i + 2]), i += 2;
    else if (!std::strcmp(argv[i], "--times")) times = true;
    else if (!std::strcmp(argv[i], "--variants")) options.full = false;
  }
  if (folder.empty()) return 2;
  if (times) options.full = false, options.still = true, options.frames = 240, options.timed = 160, options.settle = 4.0;
  ReferenceHost host;
  host.shaders = shaders;
  if (!host.create()) return std::printf("reference: no device\n"), 1;
  std::FILE* list = std::fopen((folder + (times ? "/reference_times.txt" : "/reference_runs.txt")).c_str(), only.empty() ? "w" : "a");
  {
    Pictures pictures(host, options.width, options.height);
    for (const Case& c : cases()) {
      if (!wanted(c, only, without, times)) continue;
      const RunResult r = run(host, pictures, c, options);
      std::printf("%-12s %s", c.name, r.ok ? "drawn" : "FAILED");
      for (int p = 0; p < kPasses; ++p) {
        if (r.gpu_ms[p].empty()) continue;
        const double gpu = undisturbed(r.gpu_ms[p]), cpu = undisturbed(r.cpu_ms[p]);
        std::printf("  %s %.3f ms gpu %.3f ms cpu", kPassNames[p], gpu, cpu);
        if (list) std::fprintf(list, "%s %s %.6f %.6f\n", c.name, kPassNames[p], gpu, cpu);
      }
      std::printf("\n");
      if (!times && r.ok) write_fields(folder, c, r);
      if (!r.ok) return 1;
    }
  }
  if (list) std::fclose(list);
  std::printf("reference: done\n");
  std::fflush(stdout);
  // The renderer's own threads and static objects are left as they are.
  TerminateProcess(GetCurrentProcess(), 0);
}
