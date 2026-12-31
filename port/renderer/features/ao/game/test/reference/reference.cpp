// NativeXRenderer's own occlusion and light (its gtao.cpp and ssgi.cpp on DiligentCore, from the finished build of Reborn
// 0.4.8.12) on the depth and colour that our test wrote: its pictures of the cases of runs.h, and the card's times. A test
// program only: nothing of it is part of the port's program. The build is that of the HUD's reference
// (features/hud/test/gpu/run.py).
//
// Usage: reference FOLDER [--times]
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "EngineFactoryVk.h"

#include <rex/cvar.h>

#include "glsl.h"
#include "gtao.h"
#include "ssgi.h"

#include "runs.h"

#include <windows.h>  // (after them: it takes the names near and far)

namespace g = Diligent;
namespace s = native_x_renderer;
using namespace ao_reference;

// What gtao.cpp and ssgi.cpp take from renderer.cpp, which this program leaves out.
namespace native_x_renderer::renderer {
void SkySectionBegin(int) {}
void SkySectionEnd(int) {}
bool AoDiscardOldNow() { return false; }
}  // namespace native_x_renderer::renderer

namespace {

constexpr auto kMove = g::RESOURCE_STATE_TRANSITION_MODE_TRANSITION;

std::vector<uint8_t> read_file(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void set_flags(const std::string& text) {
  rex::cvar::SetFlagByName("native_ao_strength", "3");
  for (size_t at = 0; at < text.size();) {
    const size_t end = std::min(text.find(',', at), text.size()), eq = text.find('=', at);
    rex::cvar::SetFlagByName(text.substr(at, eq - at), text.substr(eq + 1, end - eq - 1));
    at = end + 1;
  }
}

struct Program {
  g::RefCntAutoPtr<g::IRenderDevice> device;
  g::RefCntAutoPtr<g::IDeviceContext> context;
  g::RefCntAutoPtr<g::ITexture> color, target, depth, staging;
  Scene scene;

  bool create();
  bool load(const std::string& folder);
  bool draw_depth(g::ITexture* stored);
  void finish() {
    context->Flush();
    context->WaitForIdle();
    context->FinishFrame();
    device->ReleaseStaleResources();
  }
  g::RefCntAutoPtr<g::IShader> shader(const char* name, const char* text, g::SHADER_TYPE type) {
    const std::vector<uint32_t> code =
        s::CompileGlsl(type == g::SHADER_TYPE_VERTEX ? s::GlslStage::kVertex : s::GlslStage::kPixel, text, name);
    g::ShaderCreateInfo info;
    info.Desc.Name = name, info.Desc.ShaderType = type, info.Desc.UseCombinedTextureSamplers = true;
    info.ByteCode = code.data(), info.ByteCodeSize = code.size() * 4;
    g::RefCntAutoPtr<g::IShader> out;
    if (!code.empty()) device->CreateShader(info, &out);
    return out;
  }
};

bool Program::create() {
  g::IEngineFactoryVk* factory = g::GetEngineFactoryVk();
  factory->SetMessageCallback([](g::DEBUG_MESSAGE_SEVERITY severity, const char* text, const char*, const char*, int) {
    if (severity >= g::DEBUG_MESSAGE_SEVERITY_WARNING) std::printf("diligent: %s\n", text);
  });
  g::EngineVkCreateInfo info;  // as its device.cpp makes it
  info.EnableValidation = false;
  info.Features.IndependentBlend = g::DEVICE_FEATURE_STATE_ENABLED;
  info.Features.DurationQueries = g::DEVICE_FEATURE_STATE_ENABLED;
  info.DynamicHeapSize = 64u << 20;
  info.DynamicHeapPageSize = 1 << 20;
  g::IDeviceContext* contexts[1] = {};
  factory->CreateDeviceAndContextsVk(info, &device, contexts);
  context.Attach(contexts[0]);
  return device && context;
}

bool Program::load(const std::string& folder) {
  std::FILE* in = std::fopen((folder + "/scene.txt").c_str(), "r");
  if (!in) return false;
  const int read = std::fscanf(in, "%u %u %f %f %f %f %f %f %f", &scene.width, &scene.height, &scene.scale, &scene.px,
                               &scene.py, &scene.a, &scene.b, &scene.z_min, &scene.z_max);
  std::fclose(in);
  const std::vector<uint8_t> colors = read_file(folder + "/color.bin"), depths = read_file(folder + "/depth.bin");
  const size_t pixels = size_t(scene.width) * scene.height;
  if (read != 9 || colors.size() != pixels * 8 || depths.size() != pixels * 4) return false;
  g::TextureDesc d;
  d.Type = g::RESOURCE_DIM_TEX_2D, d.Width = scene.width, d.Height = scene.height;
  auto make = [&](const char* name, g::TEXTURE_FORMAT format, g::BIND_FLAGS bind, const void* data, uint32_t bytes,
                  g::RefCntAutoPtr<g::ITexture>& out) {
    d.Name = name, d.Format = format, d.BindFlags = bind;
    g::TextureSubResData sub(data, scene.width * bytes);
    g::TextureData all(&sub, 1);
    device->CreateTexture(d, data ? &all : nullptr, &out);
    return bool(out);
  };
  g::RefCntAutoPtr<g::ITexture> stored;
  if (!make("colour", g::TEX_FORMAT_RGBA16_FLOAT, g::BIND_SHADER_RESOURCE, colors.data(), 8, color) ||
      !make("target", g::TEX_FORMAT_RGBA16_FLOAT, g::BIND_SHADER_RESOURCE | g::BIND_RENDER_TARGET, nullptr, 8, target) ||
      !make("stored depth", g::TEX_FORMAT_R32_FLOAT, g::BIND_SHADER_RESOURCE, depths.data(), 4, stored) ||
      !make("depth", g::TEX_FORMAT_D32_FLOAT_S8X24_UINT, g::BIND_SHADER_RESOURCE | g::BIND_DEPTH_STENCIL, nullptr, 8,
            depth)) {
    return false;
  }
  d.Name = "read back", d.Format = g::TEX_FORMAT_RGBA16_FLOAT, d.BindFlags = g::BIND_NONE;
  d.Usage = g::USAGE_STAGING, d.CPUAccessFlags = g::CPU_ACCESS_READ;
  device->CreateTexture(d, nullptr, &staging);
  return staging && draw_depth(stored);
}

// A depth target takes no data of the processor's: a triangle over it writes the stored values.
bool Program::draw_depth(g::ITexture* stored) {
  const auto vs = shader("depth vs",
                         "#version 450\nvoid main() {\n"
                         "  gl_Position = vec4(vec2(gl_VertexIndex & 1, gl_VertexIndex >> 1) * 4.0 - 1.0, 0.5, 1.0);\n}\n",
                         g::SHADER_TYPE_VERTEX);
  const auto ps = shader("depth ps",
                         "#version 450\nlayout(set = 0, binding = 0) uniform sampler2D stored;\nvoid main() {\n"
                         "  gl_FragDepth = texelFetch(stored, ivec2(gl_FragCoord.xy), 0).r;\n}\n",
                         g::SHADER_TYPE_PIXEL);
  if (!vs || !ps) return false;
  g::GraphicsPipelineStateCreateInfo info;
  info.PSODesc.Name = "depth";
  auto& p = info.GraphicsPipeline;
  p.NumRenderTargets = 0, p.DSVFormat = g::TEX_FORMAT_D32_FLOAT_S8X24_UINT;
  p.PrimitiveTopology = g::PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  p.RasterizerDesc.CullMode = g::CULL_MODE_NONE;
  p.DepthStencilDesc.DepthEnable = true, p.DepthStencilDesc.DepthWriteEnable = true;
  p.DepthStencilDesc.DepthFunc = g::COMPARISON_FUNC_ALWAYS;
  info.pVS = vs, info.pPS = ps;
  info.PSODesc.ResourceLayout.DefaultVariableType = g::SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE;
  g::RefCntAutoPtr<g::IPipelineState> pipeline;
  device->CreateGraphicsPipelineState(info, &pipeline);
  if (!pipeline) return false;
  g::RefCntAutoPtr<g::IShaderResourceBinding> set;
  pipeline->CreateShaderResourceBinding(&set, true);
  g::IShaderResourceVariable* input = set->GetVariableByName(g::SHADER_TYPE_PIXEL, "stored");
  if (!input) return false;
  g::ITextureView* view = stored->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE);
  g::SamplerDesc point;
  point.MinFilter = point.MagFilter = point.MipFilter = g::FILTER_TYPE_POINT;
  g::RefCntAutoPtr<g::ISampler> sampler;
  device->CreateSampler(point, &sampler);
  view->SetSampler(sampler);
  input->Set(view);
  g::ITextureView* dsv = depth->GetDefaultView(g::TEXTURE_VIEW_DEPTH_STENCIL);
  context->SetRenderTargets(0, nullptr, dsv, kMove);
  context->ClearDepthStencil(dsv, g::CLEAR_DEPTH_FLAG | g::CLEAR_STENCIL_FLAG, 0.0f, 0, kMove);
  context->SetPipelineState(pipeline);
  context->CommitShaderResources(set, kMove);
  context->Draw(g::DrawAttribs(3, g::DRAW_FLAG_VERIFY_ALL));
  finish();
  return true;
}

bool run(const std::string& folder, bool times) {
  Program p;
  if (!p.create() || !p.load(folder)) return false;
  std::ifstream list(folder + "/cases.txt");
  std::string name;
  uint64_t first_frame = 0;
  float radius = 0.0f;
  for (int i = 0; list >> name >> first_frame >> radius; ++i) {
    if (times && i >= kTimed) break;
    const Case& c = kCases[i];
    if (name != c.name) return false;
    set_flags(c.settings);
    s::GtaoSettings ao = s::GtaoSettings::FromCvars();
    const s::SsgiSettings gi = s::SsgiSettings::FromCvars();
    if (radius > 0.0f) ao.radius = radius;  // renderer.cpp, ApplyOpaqueEffects
    s::Gtao gtao;
    s::Ssgi ssgi;
    if (!gtao.Initialize(p.device) || !ssgi.Initialize(p.device)) return false;
    gtao.Configure(ao);
    ssgi.Configure(gi);
    g::QueryDesc q;
    q.Name = "time", q.Type = g::QUERY_TYPE_DURATION;
    g::RefCntAutoPtr<g::IQuery> query[2];
    p.device->CreateQuery(q, &query[0]);
    p.device->CreateQuery(q, &query[1]);
    s::Mat4d same{};
    for (int k = 0; k < 4; ++k) same[k * 5] = 1.0;
    double best[2] = {1e9, 1e9};
    const uint32_t frames = times ? kTimedFrames : c.frames;
    for (uint32_t f = 0; f < frames; ++f) {
      p.context->CopyTexture(g::CopyTextureAttribs(p.color, kMove, p.target, kMove));
      auto fill = [&](auto& in) {
        in.depth = p.depth;
        in.color = p.target->GetDefaultView(g::TEXTURE_VIEW_RENDER_TARGET);
        in.width = p.scene.width, in.height = p.scene.height;
        in.projection.px = p.scene.px, in.projection.py = p.scene.py;
        in.projection.a = p.scene.a, in.projection.b = p.scene.b;
        in.z_min = p.scene.z_min, in.z_max = p.scene.z_max;
        in.scale.x = in.scale.y = p.scene.scale;
        in.frame = first_frame + f;
        if (c.vote) in.reprojection = &same, in.votes = in.offers = 100;
      };
      s::Gtao::Inputs a;
      fill(a);
      s::Ssgi::Inputs b;
      fill(b);
      b.ao_on = ao.mode > 0;
      p.context->BeginQuery(query[0]);
      if (ao.mode > 0 && !gtao.Apply(p.context, a)) return false;
      p.context->EndQuery(query[0]);
      p.context->BeginQuery(query[1]);
      if (gi.mode > 0 && !ssgi.Apply(p.context, b)) return false;
      p.context->EndQuery(query[1]);
      p.finish();
      for (int k = 0; k < 2; ++k) {
        g::QueryDataDuration out;
        if (query[k]->GetData(&out, sizeof(out), true) && out.Frequency && f > 5)
          best[k] = std::min(best[k], double(out.Duration) * 1000.0 / double(out.Frequency));
      }
    }
    if (times) {
      std::printf("time %s %.4f %.4f\n", c.name, best[0], best[1]);
      continue;
    }
    p.context->CopyTexture(g::CopyTextureAttribs(p.target, kMove, p.staging, kMove));
    p.finish();
    g::MappedTextureSubresource mapped;
    p.context->MapTextureSubresource(p.staging, 0, 0, g::MAP_READ, g::MAP_FLAG_DO_NOT_WAIT, nullptr, mapped);
    if (!mapped.pData) return false;
    std::ofstream file(folder + "/theirs_" + c.name + ".bin", std::ios::binary);
    for (uint32_t y = 0; y < p.scene.height; ++y)
      file.write(static_cast<const char*>(mapped.pData) + y * mapped.Stride, std::streamsize(p.scene.width) * 8);
    p.context->UnmapTextureSubresource(p.staging, 0, 0);
  }
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  const bool ok = argc > 1 && run(argv[1], argc > 2 && !std::strcmp(argv[2], "--times"));
  std::printf("reference: %s\n", ok ? "done" : "FAILED");
  // The renderer's own threads and static objects are left as they are.
  TerminateProcess(GetCurrentProcess(), ok ? 0 : 1);
}
