// Whether Windows' Auto HDR reaches the pictures of our presenter, read from the screen itself (docs/r2d/pc.md, "Auto HDR").
//
//   auto_hdr [--mode immediate|mailbox|vsync] [--dxgi 0|1|2|3] [--force] [--seconds 4] [--size 1280x720] [--load 0]
//            [--steps "immediate vsync immediate"]
//
// It covers the main screen with five patches on dark grey for some seconds, in front of all others, and reads the desktop in
// half floats by DXGI's duplication: nits, before the screen's own picture settings. Windows shows SDR white at the level of its
// slider and Auto HDR shows it far brighter. --dxgi: PresenterConfig::dxgi. --size: a smaller window. --load: so many ms of
// work for the card in each frame. --steps: these modes one after the other on one window, --seconds each.
//
// --force: Windows gives Auto HDR to the programs that it knows as games. With this the program asks for it for itself. The
// registry of this PC stays as it is: the program's HKEY_CURRENT_USER is a file of its own, which nobody else reads.
//
// Code 0: with --force every step without a word against it was brighter than SDR white. 4: one was not. 5: HDR is off. 3: a fault.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "../src/presenter.h"

#if !defined(_WIN32)
int main() { return std::puts("auto_hdr: Windows alone"), 0; }
#else
#include <windows.h>

#include <d3d11.h>
#include <dxgi1_6.h>

namespace {

using namespace bf::render;
using namespace bf::render::present;
using Clock = std::chrono::steady_clock;
double since(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }

struct Patch {
  float color[4];
  int x, y;  // sixteenths of the window
};
constexpr Patch kPatches[] = {{{1, 1, 1, 1}, 7, 7}, {{.5f, .5f, .5f, 1}, 3, 7}, {{1, .3f, .05f, 1}, 11, 7},
                              {{.75f, .75f, .75f, 1}, 7, 11}, {{.9f, .9f, .9f, 1}, 3, 11}};

float half(uint16_t h) {
  const int e = (h >> 10) & 31, m = h & 1023;
  const float v = e ? std::ldexp(float(m + 1024), e - 25) : std::ldexp(float(m), -24);
  return h >> 15 ? -v : v;
}

// What Windows' slider gives SDR white, in nits, and whether the screen shows HDR now.
double sdr_white() {
  UINT32 paths = 0, modes = 0;
  GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &paths, &modes);
  std::vector<DISPLAYCONFIG_PATH_INFO> path(paths);
  std::vector<DISPLAYCONFIG_MODE_INFO> mode(modes);
  if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &paths, path.data(), &modes, mode.data(), nullptr) || !paths) return 80.0;
  struct {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    ULONG level;
  } white{};  // DISPLAYCONFIG_SDR_WHITE_LEVEL
  white.header = {DISPLAYCONFIG_DEVICE_INFO_TYPE(11), sizeof(white), path[0].targetInfo.adapterId, path[0].targetInfo.id};
  return DisplayConfigGetDeviceInfo(&white.header) ? 80.0 : white.level * 80.0 / 1000.0;
}

// The nits of the patches' middles, or nothing.
std::vector<double> read_screen(int width, int height, bool& hdr) {
  IDXGIFactory1* factory = nullptr;
  IDXGIAdapter1* adapter = nullptr;
  IDXGIOutput* output = nullptr;
  IDXGIOutput6* screen = nullptr;
  ID3D11Device* device = nullptr;
  ID3D11DeviceContext* context = nullptr;
  IDXGIOutputDuplication* copy = nullptr;
  std::vector<double> out;
  const DXGI_FORMAT format = DXGI_FORMAT_R16G16B16A16_FLOAT;
  DXGI_OUTPUT_DESC1 desc{};
  if (CreateDXGIFactory1(IID_PPV_ARGS(&factory)) < 0 || factory->EnumAdapters1(0, &adapter) < 0 || adapter->EnumOutputs(0, &output) < 0 ||
      output->QueryInterface(IID_PPV_ARGS(&screen)) < 0 || screen->GetDesc1(&desc) < 0 ||
      D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context) < 0 ||
      screen->DuplicateOutput1(device, 0, 1, &format, &copy) < 0)
    return out;
  hdr = desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
  for (int tries = 0, seen = 0; tries < 100 && out.empty(); ++tries) {
    DXGI_OUTDUPL_FRAME_INFO info{};
    IDXGIResource* resource = nullptr;
    if (copy->AcquireNextFrame(100, &info, &resource) < 0) continue;
    if (++seen > 2) {
      ID3D11Texture2D *texture = nullptr, *read = nullptr;
      resource->QueryInterface(IID_PPV_ARGS(&texture));
      D3D11_TEXTURE2D_DESC all{};
      texture->GetDesc(&all);
      all.Usage = D3D11_USAGE_STAGING, all.BindFlags = all.MiscFlags = 0, all.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      D3D11_MAPPED_SUBRESOURCE bytes{};
      if (all.Format == format && device->CreateTexture2D(&all, nullptr, &read) >= 0) {
        context->CopyResource(read, texture);
        if (context->Map(read, 0, D3D11_MAP_READ, 0, &bytes) >= 0) {
          for (const Patch& p : kPatches)
            for (int c = 0; c < 3; ++c) {
              uint16_t v = 0;
              std::memcpy(&v, static_cast<const char*>(bytes.pData) + size_t((p.y + 1) * height / 16) * bytes.RowPitch +
                                  size_t((p.x + 1) * width / 16) * 8 + size_t(c) * 2, 2);
              out.push_back(half(v) * 80.0);
            }
          context->Unmap(read, 0);
        }
        read->Release();
      }
      texture->Release();
    }
    resource->Release();
    copy->ReleaseFrame();
  }
  for (IUnknown* p : {static_cast<IUnknown*>(copy), static_cast<IUnknown*>(context), static_cast<IUnknown*>(device),
                      static_cast<IUnknown*>(screen), static_cast<IUnknown*>(output), static_cast<IUnknown*>(adapter),
                      static_cast<IUnknown*>(factory)})
    if (p) p->Release();
  return out;
}

bool ask_for_auto_hdr() {
  wchar_t path[MAX_PATH] = {}, file[MAX_PATH] = {};
  GetModuleFileNameW(nullptr, path, MAX_PATH);
  std::wstring hive = path, name = hive.substr(hive.rfind(L'\\') + 1);
  std::swprintf(file, MAX_PATH, L"-%lu.hive", GetCurrentProcessId());
  hive += file;
  HKEY root = nullptr;
  if (RegLoadAppKeyW(hive.c_str(), &root, KEY_ALL_ACCESS, 0, 0)) return false;
  const auto put = [&](const wchar_t* key, const wchar_t* what, const std::wstring& value) {
    HKEY k = nullptr;
    if (RegCreateKeyExW(root, key, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &k, nullptr)) return false;
    const bool good = !RegSetValueExW(k, what, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()), DWORD(value.size() + 1) * 2);
    RegCloseKey(k);
    return good;
  };
  return put(L"Software\\Microsoft\\Direct3D\\auto_hdr", L"Name", name) &&
         put(L"Software\\Microsoft\\Direct3D\\auto_hdr", L"D3DBehaviors", L"BufferUpgradeOverride=1;BufferUpgradeEnable10Bit=1") &&
         put(L"Software\\Microsoft\\DirectX\\UserGpuPreferences", L"DirectXUserGlobalSettings", L"AutoHDREnable=1;") &&
         !RegOverridePredefKey(HKEY_CURRENT_USER, root);
}

LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }
void pump() {
  for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  std::string mode = "immediate", steps;
  double seconds = 4.0, load = 0.0;
  bool force = false;
  int width = GetSystemMetrics(SM_CXSCREEN), height = GetSystemMetrics(SM_CYSCREEN);
  PresenterConfig pc;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    const char* const v = i + 1 < argc ? argv[i + 1] : "";
    if (a == "--force") force = true;
    else if (++i, a == "--mode") mode = v;
    else if (a == "--dxgi") pc.dxgi = DxgiUse(std::atoi(v));
    else if (a == "--seconds") seconds = std::atof(v);
    else if (a == "--load") load = std::atof(v);
    else if (a == "--steps") steps = v;
    else if (a == "--size") std::sscanf(v, "%dx%d", &width, &height);
  }
  if (force && !ask_for_auto_hdr()) return std::puts("no registry of its own"), 3;
  WNDCLASSW kind{};
  kind.lpfnWndProc = proc, kind.hInstance = GetModuleHandleW(nullptr), kind.lpszClassName = L"auto_hdr";
  kind.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
  RegisterClassW(&kind);
  const HWND window = CreateWindowExW(0, L"auto_hdr", L"Auto HDR test", WS_POPUP | WS_VISIBLE, 0, 0, width, height, nullptr, nullptr,
                                      kind.hInstance, nullptr);
  SetForegroundWindow(window);
  pump();
  backend::Instance instance;
  backend::Surface surface;
  backend::Device device;
  backend::CommandPool pool;
  backend::Allocator allocator;
  Presenter presenter;
  std::string error;
  backend::set_log([](int level, const char* text) { std::printf("  [%d] %s\n", level, text); });
  backend::Window from;
  from.kind = backend::WindowKind::kWin32, from.display = kind.hInstance, from.window = window;
  backend::DeviceConfig dc;
  dc.surface = &surface;
  dc.share_pictures = true;
  pc.present_mode = "immediate";
  if (!instance.create({}, &error) || !surface.create(instance, from, &error) || !device.create(instance, dc, &error) ||
      !allocator.create(device) || !pool.create(device, device.graphics))
    return std::printf("%s\n", error.c_str()), 3;
  pc.allocator = &allocator;
  if (steps.empty()) steps = mode;
  std::istringstream list(steps);
  int code = 0;
  bool made = false;
  backend::Buffer filled;
  if (!allocator.make_buffer(VkDeviceSize(64) << 20, VK_BUFFER_USAGE_TRANSFER_DST_BIT, backend::MemoryUse::kDevice, filled)) return 3;
  double fill_ms = 1.0;
  {
    const VkCommandBuffer cmd = pool.begin();
    for (int i = 0; i < 200; ++i) device.fn.vkCmdFillBuffer(cmd, filled.handle, 0, VK_WHOLE_SIZE, uint32_t(i));
    const auto begun = Clock::now();
    device.graphics.wait(pool.submit(cmd));
    fill_ms = since(begun) * 1000.0 / 200.0;
  }
  for (std::string step; list >> step;) {
    if (step == "mailbox") pc.present_mode = step;
    presenter.set_vsync(step == "vsync" ? 1 : step == "immediate" ? 0 : -1);
    const auto asked = Clock::now();
    if (!made && !presenter.create(device, surface, uint32_t(width), uint32_t(height), pc, &error)) return std::printf("%s\n", error.c_str()), 3;
    made = true;
    double first = 0.0;
    std::vector<double> nits;
    bool hdr = false;
    uint64_t frames = 0;
    double longest = 0.0;
    std::thread reader([&] {
      Sleep(DWORD(seconds * 500.0));
      nits = read_screen(width, height, hdr);
    });
    const auto begun = Clock::now();
    const int fills = load > 0.0 ? std::max(1, int(load / fill_ms + 0.5)) : 0;
    while (since(begun) < seconds) {
      const auto one = Clock::now();
      pump();
      const VkCommandBuffer cmd = pool.begin();
      for (int i = 0; i < fills; ++i) device.fn.vkCmdFillBuffer(cmd, filled.handle, 0, VK_WHOLE_SIZE, uint32_t(i));
      PassTarget target;
      if (!presenter.begin(cmd, target)) {
        presenter.hidden(pool.submit(cmd));
        continue;
      }
      VkRenderingAttachmentInfo at{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
      at.imageView = target.view, at.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      at.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, at.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      at.clearValue.color = {{.1f, .1f, .12f, 1.f}};
      VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
      info.renderArea.extent = {target.width, target.height}, info.layerCount = 1, info.colorAttachmentCount = 1, info.pColorAttachments = &at;
      device.fn.vkCmdBeginRendering(cmd, &info);
      for (const Patch& p : kPatches) {
        VkClearAttachment color{VK_IMAGE_ASPECT_COLOR_BIT, 0, {}};
        std::memcpy(color.clearValue.color.float32, p.color, sizeof(p.color));
        const VkClearRect rect{{{int32_t(p.x * target.width / 16), int32_t(p.y * target.height / 16)}, {target.width / 8, target.height / 8}}, 0, 1};
        device.fn.vkCmdClearAttachments(cmd, 1, &color, 1, &rect);
      }
      device.fn.vkCmdEndRendering(cmd);
      presenter.end(cmd, VK_NULL_HANDLE);
      const backend::Queue::Wait wait = presenter.wait();
      const VkSemaphore signal = presenter.signal();
      presenter.present(pool.submit(cmd, &wait, 1, &signal, 1));
      if (!frames++) first = since(asked) * 1000.0;
      else longest = std::max(longest, since(one) * 1000.0);
    }
    const double all = since(begun);
    reader.join();
    const double white = sdr_white();
    std::printf("%s: %.0f pictures a second (%.3f ms each), the longest %.1f ms, the first after %.0f ms; the screen shows %s\n", step.c_str(),
                double(frames) / all, all * 1000.0 / double(std::max<uint64_t>(frames, 1)), longest, first, hdr ? "HDR" : "SDR");
    if (nits.empty()) {
      std::puts("  the screen could not be read");
      code = std::max(code, 3);
      continue;
    }
    std::printf("  SDR white is %.0f nits by Windows' slider; in nits:", white);
    for (size_t i = 0; i < std::size(kPatches); ++i) std::printf(" %.2f %.2f %.2f -> %.0f %.0f %.0f;", kPatches[i].color[0], kPatches[i].color[1],
                                                                 kPatches[i].color[2], nits[i * 3], nits[i * 3 + 1], nits[i * 3 + 2]);
    const bool bright = hdr && nits[0] > white * 1.2;
    std::printf(" Auto HDR: %s\n", bright ? "yes" : "no");
    if (force && !bright) code = std::max(code, backend::hdr_on_screen(window) ? 4 : 5);
  }
  presenter.destroy();
  allocator.destroy(filled);
  DestroyWindow(window);
  return code;
}
#endif
