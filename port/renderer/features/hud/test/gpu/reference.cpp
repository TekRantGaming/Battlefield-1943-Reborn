// The reference of the GPU tests (docs/r2d/hud.md): NativeXRenderer's own screen_comfort.cpp, ground_rings.cpp and
// ground_decal.cpp on DiligentCore, from the finished build of Reborn 0.4.8.12, drawing the frames of runs.h and writing
// its pictures and times to files. A test program only: nothing of it is part of the port's program. run.py compiles
// and links it with the flags of that build.
//
// Usage: bf_hud_reference --out FOLDER --shaders FOLDER [--times]
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

#include "EngineFactoryVk.h"

#include <native_x_renderer/native_x_renderer.h>
#include <rex/cvar.h>

#include "glsl.h"
#include "ground_decal.h"
#include "ground_rings.h"
#include "screen_comfort.h"
#include "sky.h"
#include "terrain.h"

#include <windows.h>  // (after them: it takes the names near and far)

namespace g = Diligent;
namespace s = native_x_renderer;

#include "runs.h"

extern "C" long long held_clock;  // ../../../weather/test/reference_clock.cpp: the steady clock of the renderer's code

// What sky.cpp takes from renderer.cpp and native_x_renderer.cpp, which this program leaves out.
namespace native_x_renderer::renderer {
void SkySectionBegin(int) {}
void SkySectionEnd(int) {}
bool ParityStrikeAt(const WsParityStrike&, float[3], float[3]) { return false; }
}  // namespace native_x_renderer::renderer
namespace native_x_renderer {
void NoteEyeCovered(bool) {}
void NoteRainHere(float, float) {}
void NoteWindHere(float, float) {}
std::atomic<bool> g_frame_dump_now{false};
bool BossQuaking(float*, double*, double*) { return false; }
}  // namespace native_x_renderer

namespace {

using namespace marks_test;
constexpr auto kMove = g::RESOURCE_STATE_TRANSITION_MODE_TRANSITION;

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
    context->WaitForIdle();
    context->FinishFrame();
    device->ReleaseStaleResources();
    return true;
  }
  bool read(g::ITexture* texture, Field& out) override {
    const g::TextureDesc from = texture->GetDesc();
    if (from.Format != g::TEX_FORMAT_RGBA16_FLOAT) return false;
    g::TextureDesc d;
    d.Name = "read back", d.Type = g::RESOURCE_DIM_TEX_2D, d.Width = from.Width, d.Height = from.Height;
    d.Format = from.Format, d.Usage = g::USAGE_STAGING, d.CPUAccessFlags = g::CPU_ACCESS_READ;
    g::RefCntAutoPtr<g::ITexture> staging;
    device->CreateTexture(d, nullptr, &staging);
    frame([&](g::IDeviceContext& x) {
      g::CopyTextureAttribs copy(texture, kMove, staging, kMove);
      x.CopyTexture(copy);
    });
    g::MappedTextureSubresource mapped;
    context->MapTextureSubresource(staging, 0, 0, g::MAP_READ, g::MAP_FLAG_DO_NOT_WAIT, nullptr, mapped);
    if (!mapped.pData) return false;
    out.width = from.Width, out.height = from.Height;
    out.texels.resize(size_t(from.Width) * from.Height * 4);
    for (uint32_t y = 0; y < from.Height; ++y) {
      const auto* row = reinterpret_cast<const uint16_t*>(static_cast<const uint8_t*>(mapped.pData) + y * mapped.Stride);
      for (uint32_t i = 0; i < from.Width * 4; ++i) out.texels[size_t(y) * from.Width * 4 + i] = half_to_float(row[i]);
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
    info.Desc.UseCombinedTextureSamplers = true;
    info.ByteCode = code.data(), info.ByteCodeSize = code.size() * 4;
    g::RefCntAutoPtr<g::IShader> out;
    if (!code.empty()) device->CreateShader(info, &out);
    return out;
  }
  g::RefCntAutoPtr<g::ITexture> multisampled(const g::TextureDesc& desc) override {
    g::RefCntAutoPtr<g::ITexture> out;
    device->CreateTexture(desc, nullptr, &out);
    return out;
  }
  void clock(double seconds) override { held_clock = std::llround(seconds * 1e7); }
  double real_ms() override {
    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    return double(now.QuadPart) * 1000.0 / double(frequency.QuadPart);
  }
};

void set_level(int level) {
  rex::cvar::SetFlagByName("native_x_renderer_reduce_flashes", level == 2 ? "minimal" : level == 1 ? "reduced" : "off");
  s::UpdateFlashLevel();
}

struct Times {
  std::vector<double> gpu, cpu;
};

bool run_comfort(ReferenceHost& host, const std::string& folder, bool times, std::FILE* list) {
  double now = 1000.0;
  for (const ComfortCase& c : comfort_cases()) {
    s::ScreenComfort comfort;
    Timer timer(host);
    Times spent;
    g::RefCntAutoPtr<g::ITexture> kept;
    const int frames = times ? 200 : c.frames;
    for (int i = 0; i < frames; ++i) {
      now += c.step(i);
      host.clock(now);
      set_level(c.level(i));
      s::SetColourFilter(c.matrix(i));
      g::RefCntAutoPtr<g::ITexture> picture = times && kept ? kept : comfort_texture(host, c, i);
      if (times) kept = picture;
      g::ITextureView* out = nullptr;
      host.frame([&](g::IDeviceContext& x) {
        x.BeginQuery(timer.query);
        const double start = host.real_ms();
        out = comfort.Apply(host.device, &x, picture->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE), c.width, c.height, true);
        spent.cpu.push_back(host.real_ms() - start);
        x.EndQuery(timer.query);
      });
      if (double ms = 0.0; timer.read(ms) && i > 5) spent.gpu.push_back(ms);
      if (times) continue;
      Field field;
      if (out && !host.read(out->GetTexture(), field)) return false;
      char name[96];
      std::snprintf(name, sizeof(name), "/comfort_%s_%02d.bin", c.name, i);
      if (!out) field.width = field.height = 1, field.texels = {-1.0f, 0.0f, 0.0f, 0.0f};  // nothing was done
      if (!write_field(folder + name, field)) return false;
    }
    if (list) std::fprintf(list, "comfort %s %.6f %.6f\n", c.name, undisturbed(spent.gpu), undisturbed(spent.cpu));
    std::printf("comfort %-10s %d frames\n", c.name, frames);
  }
  return true;
}

bool run_marks(ReferenceHost& host, const std::string& folder, bool times, std::FILE* list) {
  SceneTargets targets;
  const Drawing d = drawing();
  s::GroundDecal decal;
  decal.vertices = d.vertices.data(), decal.vertex_count = uint32_t(d.vertices.size() / 5);
  decal.rgba = d.rgba.data(), decal.width = d.width, decal.height = d.height;
  for (int i = 0; i < 2; ++i) decal.right[i] = d.right[i], decal.up[i] = d.up[i];
  decal.fade_from = d.fade_from, decal.fade_to = d.fade_to;
  s::SetGroundDecal(&decal);
  s::GroundRing rings[4];
  for (int i = 0; i < 4; ++i) {
    std::copy(kRings[i].centre, kRings[i].centre + 3, rings[i].centre);
    std::copy(kRings[i].colour, kRings[i].colour + 4, rings[i].colour);
    rings[i].radius = kRings[i].radius, rings[i].width = kRings[i].width, rings[i].turn = kRings[i].turn;
  }
  auto shadow = shadow_texture(host);
  float rows[3][3][4];
  shadow_rows(rows);
  s::GroundDecalPass decal_pass;
  s::GroundRings rings_pass;
  constexpr float kNoon = 195.0f;
  std::FILE* light = times ? nullptr : std::fopen((folder + "/marks_light.txt").c_str(), "w");
  for (const MarksCase& c : marks_cases()) {
    if (!targets.make(host, c.width, c.height, c.samples)) return false;
    const View v = view_of(c);
    s::TerrainFrame t;
    t.valid = true;
    std::memcpy(t.scale, kScale, sizeof(kScale)), std::memcpy(t.offset, kOffset, sizeof(kOffset));
    std::memcpy(t.uv, kUv, sizeof(kUv));
    t.depth_func = uint8_t(g::COMPARISON_FUNC_GREATER_EQUAL);
    g::RefCntAutoPtr<g::ITexture> heights;
    if (c.heightmap >= 0) {
      heights = height_texture(host, c.heightmap);
      t.height = heights->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE);
    }
    t.height_size = kHeightSize, t.height_unorm = c.heightmap > 0;
    t.partition_count = 2;
    for (int p = 0; p < 2; ++p) {
      s::TerrainFrame::Partition& part = t.partitions[p];
      std::memcpy(part.wvp, v.wvp[p], sizeof(part.wvp));
      part.viewport = g::Viewport(0.0f, 0.0f, float(c.width), float(c.height), v.depth[p][0], v.depth[p][1]);
      part.scissor = g::Rect(p ? v.far_from : 0, 0, int32_t(c.width), int32_t(c.height));
      for (int i = 0; i < 3; ++i) part.ndc_scale[i] = 1.0f;
      part.ndc_offset[0] = 1.0f / float(c.width), part.ndc_offset[1] = -1.0f / float(c.height);
    }
    if (light) {
      const s::SkyLight at = s::SkyLightUnderClouds(c.hour, c.weather);
      std::fprintf(light, "%s %a %a %a %a %a %a %a %a\n", c.name, at.key[0], at.key[1], at.key[2], at.sky[0], at.sky[1],
                   at.sky[2], at.sun_elevation, at.sun_turn);
    }
    Timer decal_timer(host), rings_timer(host);
    Times decal_spent, rings_spent;
    const int frames = times ? 200 : 1;
    for (int i = 0; i < frames; ++i) {
      host.clock(2000.0 + i / 60.0);
      s::SetGroundRings(rings, 4);
      bool drawn[2] = {};
      host.frame([&](g::IDeviceContext& x) {
        targets.draw(x, scene_constants(c, v));
        x.BeginQuery(decal_timer.query);
        double start = host.real_ms();
        drawn[0] = decal_pass.Draw(host.device, &x, t, c.hour, c.weather, kNoon,
                                   c.shadow ? shadow->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE) : nullptr,
                                   c.shadow ? rows : nullptr,
                                   targets.drawn_color()->GetDefaultView(g::TEXTURE_VIEW_RENDER_TARGET),
                                   targets.drawn_depth()->GetDefaultView(g::TEXTURE_VIEW_DEPTH_STENCIL));
        decal_spent.cpu.push_back(host.real_ms() - start);
        x.EndQuery(decal_timer.query);
        if (targets.multisampled() && !times) targets.split(x);
      });
      Field field;
      char name[96];
      if (!times) {
        if (!host.read(targets.seen(), field)) return false;
        std::snprintf(name, sizeof(name), "/decal_%s.bin", c.name);
        if (!write_field(folder + name, field)) return false;
      }
      host.frame([&](g::IDeviceContext& x) {
        targets.draw(x, scene_constants(c, v));
        x.BeginQuery(rings_timer.query);
        double start = host.real_ms();
        drawn[1] = rings_pass.Draw(host.device, &x, t, c.hour, c.weather,
                                   targets.drawn_color()->GetDefaultView(g::TEXTURE_VIEW_RENDER_TARGET),
                                   targets.depth->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE));
        rings_spent.cpu.push_back(host.real_ms() - start);
        x.EndQuery(rings_timer.query);
        if (targets.multisampled() && !times) targets.split(x);
      });
      if (!times) {
        if (!host.read(targets.seen(), field)) return false;
        std::snprintf(name, sizeof(name), "/rings_%s.bin", c.name);
        if (!write_field(folder + name, field)) return false;
        std::printf("marks   %-10s decal %s, rings %s\n", c.name, drawn[0] ? "drawn" : "not", drawn[1] ? "drawn" : "not");
      }
      if (double ms = 0.0; decal_timer.read(ms) && i > 5) decal_spent.gpu.push_back(ms);
      if (double ms = 0.0; rings_timer.read(ms) && i > 5) rings_spent.gpu.push_back(ms);
    }
    if (list) {
      std::fprintf(list, "decal %s %.6f %.6f\n", c.name, undisturbed(decal_spent.gpu), undisturbed(decal_spent.cpu));
      std::fprintf(list, "rings %s %.6f %.6f\n", c.name, undisturbed(rings_spent.gpu), undisturbed(rings_spent.cpu));
    }
  }
  if (light) std::fclose(light);
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  std::string folder, shaders;
  bool times = false;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--out") && i + 1 < argc) folder = argv[++i];
    else if (!std::strcmp(argv[i], "--shaders") && i + 1 < argc) shaders = argv[++i];
    else if (!std::strcmp(argv[i], "--times")) times = true;
  }
  if (folder.empty()) return 2;
  ReferenceHost host;
  host.shaders = shaders;
  if (!host.create()) return std::printf("reference: no device\n"), 1;
  std::FILE* list = times ? std::fopen((folder + "/reference_times.txt").c_str(), "w") : nullptr;
  const bool ok = run_comfort(host, folder, times, list) && run_marks(host, folder, times, list);
  if (list) std::fclose(list);
  std::printf("reference: %s\n", ok ? "done" : "FAILED");
  std::fflush(stdout);
  // The renderer's own threads and static objects are left as they are.
  TerminateProcess(GetCurrentProcess(), ok ? 0 : 1);
}
