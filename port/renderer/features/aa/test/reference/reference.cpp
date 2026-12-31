// NativeXRenderer's own antialiasing (its aa.cpp on DiligentCore, from the finished build of Reborn 0.4.8.12) on the
// picture of runs.h, for run.py --reference: what it makes of it and the card's time. A test program only: nothing of it
// is part of the port's program. The build is that of the HUD's reference (features/hud/test/gpu/run.py).
//
// Usage: reference FOLDER
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "EngineFactoryVk.h"

#include "aa.cpp"  // the file itself: its last function would pull in the whole renderer from the library

#include "runs.h"

#include <windows.h>  // (after them: it takes the names near and far)

namespace g = Diligent;
namespace s = native_x_renderer;
using namespace aa_reference;

// What that last function, a test of every shader, calls of other files.
namespace native_x_renderer {
int TestTaaShaders() { return 0; }
int TestMotionBlurShaders() { return 0; }
int TestDofShaders() { return 0; }
int TestSunRaysShaders() { return 0; }
int TestScreenComfortShaders() { return 0; }
int TestSkyShaders() { return 0; }
int TestGroundFogShader() { return 0; }
int TestCloudMassShaders() { return 0; }
int TestWeaponSkinShaders() { return 0; }
}  // namespace native_x_renderer

namespace {

constexpr auto kMove = g::RESOURCE_STATE_TRANSITION_MODE_TRANSITION;

bool run(const std::string& folder) {
  g::IEngineFactoryVk* factory = g::GetEngineFactoryVk();
  factory->SetMessageCallback([](g::DEBUG_MESSAGE_SEVERITY severity, const char* text, const char*, const char*, int) {
    if (severity >= g::DEBUG_MESSAGE_SEVERITY_WARNING) std::printf("diligent: %s\n", text);
  });
  // As its device.cpp makes it.
  g::EngineVkCreateInfo info;
  info.EnableValidation = false;
  info.Features.IndependentBlend = g::DEVICE_FEATURE_STATE_ENABLED;
  info.Features.DurationQueries = g::DEVICE_FEATURE_STATE_ENABLED;
  info.DynamicHeapSize = 64u << 20;
  info.DynamicHeapPageSize = 1 << 20;
  g::RefCntAutoPtr<g::IRenderDevice> device;
  g::RefCntAutoPtr<g::IDeviceContext> context;
  g::IDeviceContext* contexts[1] = {};
  factory->CreateDeviceAndContextsVk(info, &device, contexts);
  context.Attach(contexts[0]);
  if (!device || !context) return false;
  for (const Picture& shown : pictures(folder)) {
    const std::vector<uint64_t>& texels = shown.texels;
    g::TextureDesc d;
    d.Name = "picture", d.Type = g::RESOURCE_DIM_TEX_2D, d.Width = kWidth, d.Height = kHeight;
    d.Format = g::TEX_FORMAT_RGBA16_FLOAT, d.BindFlags = g::BIND_SHADER_RESOURCE | g::BIND_RENDER_TARGET;
    g::TextureSubResData sub(texels.data(), kWidth * 8);
    g::TextureData data(&sub, 1);
    g::RefCntAutoPtr<g::ITexture> source, target, staging;
    device->CreateTexture(d, &data, &source);
    device->CreateTexture(d, nullptr, &target);
    d.Name = "read back", d.BindFlags = g::BIND_NONE, d.Usage = g::USAGE_STAGING;
    d.CPUAccessFlags = g::CPU_ACCESS_READ;
    device->CreateTexture(d, nullptr, &staging);
    g::QueryDesc q;
    q.Name = "time", q.Type = g::QUERY_TYPE_DURATION;
    g::RefCntAutoPtr<g::IQuery> query;
    device->CreateQuery(q, &query);
    if (!source || !target || !staging || !query) return false;
    int number = -1;
    for (const char* name : kMethods) {
      const bool times = timed(++number);
      s::Antialiasing method;
      if (!method.Initialize(device, s::Antialiasing::ParseMode(name))) return false;
      std::vector<double> spent;
      for (uint32_t i = 0; i < (times ? kFrames : 1); ++i) {
        context->CopyTexture(g::CopyTextureAttribs(source, kMove, target, kMove));
        context->BeginQuery(query);
        method.Apply(context, target, target->GetDefaultView(g::TEXTURE_VIEW_RENDER_TARGET));
        context->EndQuery(query);
        context->Flush();
        context->WaitForIdle();
        context->FinishFrame();
        g::QueryDataDuration out;
        if (query->GetData(&out, sizeof(out), true) && out.Frequency && i > 5)
          spent.push_back(double(out.Duration) * 1000.0 / double(out.Frequency));
      }
      if (times) std::printf("time %s %s %.4f\n", name, shown.name.c_str(), undisturbed(spent));
      context->CopyTexture(g::CopyTextureAttribs(target, kMove, staging, kMove));
      context->Flush();
      context->WaitForIdle();
      g::MappedTextureSubresource mapped;
      context->MapTextureSubresource(staging, 0, 0, g::MAP_READ, g::MAP_FLAG_DO_NOT_WAIT, nullptr, mapped);
      if (!mapped.pData) return false;
      std::ofstream file(folder + "/theirs_" + name + "_" + shown.name + ".bin", std::ios::binary);
      for (uint32_t y = 0; y < kHeight; ++y)
        file.write(static_cast<const char*>(mapped.pData) + y * mapped.Stride, std::streamsize(kWidth) * 8);
      context->UnmapTextureSubresource(staging, 0, 0);
    }
  }
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  const bool ok = argc > 1 && run(argv[1]);
  std::printf("reference: %s\n", ok ? "done" : "FAILED");
  // The renderer's own threads and static objects are left as they are.
  TerminateProcess(GetCurrentProcess(), ok ? 0 : 1);
}
