// The test of our present (task T-0210): ours against NativeXRenderer's own code and shaders, on the GPU.
//
// The rules (src/rules.h) against NativeXRenderer's text on random inputs: the render scale, the scaling's passes and
// sharpness, the letterbox, the present modes, NVIDIA's constants and tables. Then the chain (src/chain.h): a random
// front buffer, guest format, swizzle, gamma ramp, window size, filter and sharpness; our Chain composes into one
// image, and NativeXRenderer's ComposePicture (with its DisplayGamma and Scaling) records what it draws into the
// other, which this test runs with NativeXRenderer's own shaders as DiligentCore runs them (the viewport flipped in
// y, the scissor the rectangle, its immutable samplers). In every other round our chain has the original's passes and
// images (ChainConfig::as_original): every byte of the two images must be equal then, and so must the area the picture
// took. In the others it goes its own way with 10 bits between the passes: a picture that is only put through the ramp is
// equal too, and what a filter makes of it is a step of 255 off at most. How often is printed. Then the overlay (src/overlay.h, through ../game/overlay_imgui.h) the same way with random
// Dear ImGui 1.92 frames and texture requests over several frames, against NativeXRenderer 0.4.8.7's Overlay. Then the
// pages before the game (src/pregame.h) against its pregame.cpp on the hidden window. Then the
// presenter (src/presenter.h) on a hidden window: the present mode for every setting, frames presented, a picture
// copied from the swap chain's image equal to the chain's. And a driver that refuses calls for a while: the picture is
// back when it takes them again. And the card's clock (src/frame_times.h): what the card waits for is not in a frame's
// time.
//
// Usage: test_present --nxr DIR [--rounds N] [--seed N] [--no-gpu]. Exit code 0 when every check passed.
#if !defined(_WIN32)  // what needs a window of its own runs on Windows alone, and its helpers stand here for both
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wunused-const-variable"
#pragma clang diagnostic ignored "-Wunused-parameter"
#endif

#include "../../../backend/pretend.h"
#include "../../../backend/watch.h"
#include "../../../draw/test/other_card.h"
#include "../src/chain.h"
#include "../src/frame_times.h"
#include "../src/overlay.h"
#include "../src/pregame.h"
#include "../src/presenter.h"
#include "nxr_record.h"

// Dear ImGui of the SDK, header only. Its asserts are off, as in a release build (nxr_present.cc does the same).
#define IM_ASSERT(_EXPR) ((void)0)
#include <imgui.h>

#include "../game/overlay_imgui.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#endif

using namespace bf::render;
using namespace bf::render::present;

namespace {

int g_failures = 0;
uint64_t g_checks = 0;

void expect(bool ok, const char* what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures <= 40) std::printf("FAIL %s\n", what);
  }
}

// What has to be so within a time. On a PC that others fill it says how full that is and not what our code does, so it is a
// line in the log there, and a check with --times, for a quiet PC.
bool g_times = false;
void in_time(bool ok, const char* what) {
  if (g_times) return expect(ok, what);
  if (!ok) std::printf("SLOW %s\n", what);
}
#if defined(_WIN32)
// How busy the PC's processors were since the last call, 0 to 1.
class PcLoad {
 public:
  PcLoad() { read(idle_, all_); }
  double since() {
    const uint64_t idle = idle_, all = all_;
    read(idle_, all_);
    return all_ > all ? 1.0 - double(idle_ - idle) / double(all_ - all) : 0.0;
  }

 private:
  static void read(uint64_t& idle, uint64_t& all) {
    FILETIME i{}, kernel{}, user{};  // the kernel's time has the idle one in it
    GetSystemTimes(&i, &kernel, &user);
    const auto count = [](const FILETIME& t) { return uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime; };
    idle = count(i), all = count(kernel) + count(user);
  }
  uint64_t idle_ = 0, all_ = 0;
};
#endif
constexpr double kNever = 30000.0;  // ms: a wait that comes to this waits for something that never comes

std::mt19937 g_rng;
uint32_t rnd(uint32_t n) { return n ? uint32_t(g_rng() % n) : 0; }
float rndf(float lo, float hi) { return lo + (hi - lo) * float(g_rng() % 1000001) / 1000000.0f; }

bool same_float(float a, float b) {
  uint32_t x, y;
  std::memcpy(&x, &a, 4);
  std::memcpy(&y, &b, 4);
  return x == y;
}

std::vector<uint32_t> read_spirv(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  std::vector<uint32_t> words(bytes.size() / 4);
  if (!words.empty()) std::memcpy(words.data(), bytes.data(), words.size() * 4);
  return words;
}

// ---------------------------------------------------------------------------------------------------------------
// The rules.

// What is shown when nothing lies at the game's front buffer (LastFront, D408), beside the original's rule as
// PresentFrontBuffer has it.
void test_last_front() {
  LastFront front;
  uint32_t last = 0, in_a_row = 0, stood_in = 0;
  uint64_t missing = 0;
  for (uint32_t run = 0; run < 600; ++run) {
    const bool picture = run % 2 == 1;
    const uint32_t address = 0x1000 * (run < 4 ? 1 : 1 + rnd(3)), frames = 1 + rnd(picture ? 4 : 70);
    for (uint32_t f = 0; f < frames; ++f) {
      uint32_t theirs = 0;
      const uint32_t before = in_a_row;
      if (picture) {
        last = address;
        in_a_row = 0;
      } else {
        ++in_a_row;
        ++missing;
        if (in_a_row >= 30 && last && last != address) theirs = last;
      }
      expect(front.note(address, picture) == theirs, "the picture that stands in");
      expect(front.missing() == missing && front.in_a_row() == in_a_row, "the presents without a picture");
      expect(front.ended() == (picture && before >= 30 ? before : 0), "a picture again");
      expect(!picture || !front.tells(), "no line for a present with a picture");
      stood_in += theirs != 0;
    }
  }
  expect(stood_in > 100, "a picture stood in for another");
}

void test_rules(uint32_t rounds) {
  char what[256];
  for (uint32_t r = 0; r < rounds; ++r) {
    // The render scale.
    ScaleInputs in;
    const uint32_t guests[][2] = {{1280, 720}, {1280, 720}, {640, 480}, {1, 1}, {0, 0}, {1920, 1080}};
    const auto& g = guests[rnd(6)];
    in.guest_width = g[0];
    in.guest_height = g[1];
    in.widens_cameras = rnd(4) != 0;
    const uint32_t outputs[][2] = {{1280, 720}, {1920, 1080}, {2560, 1440}, {3840, 2160}, {3440, 1440},
                                   {1920, 1200}, {800, 600},  {1024, 768},  {0, 0},     {3200, 1800}};
    const auto& o = outputs[rnd(10)];
    in.output_width = rnd(3) ? o[0] : rnd(5000);
    in.output_height = rnd(3) ? o[1] : rnd(3000);
    in.max_texture_2d = rnd(5) ? 16384 : rnd(3) ? 4096 : 0;
    in.fill_screen = rnd(3) != 0;
    in.aspect = rnd(3) ? 0.0 : double(rndf(-1.0f, 3.0f));
    in.resolution_scale = rnd(3) ? 0.0 : double(rndf(-1.0f, 4.0f));
    const double ratios[] = {0.0, 1.0, 1.5, 1.7, 2.0, 0.667, 1.0005, 100.0 / 67.0};
    in.upscale_ratio = ratios[rnd(8)];
    const ScaleChoice ours = choose_render_scale(in);
    const nxr_ref::ScaleOut theirs = nxr_ref::choose_scale({in.guest_width, in.guest_height, in.widens_cameras,
                                                            in.output_width, in.output_height, in.max_texture_2d,
                                                            in.fill_screen, in.aspect, in.resolution_scale,
                                                            in.upscale_ratio});
    std::snprintf(what, sizeof(what), "render scale for %ux%u into %ux%u (ours %g x %g, theirs %g x %g)",
                  in.guest_width, in.guest_height, in.output_width, in.output_height, ours.scale.x, ours.scale.y,
                  theirs.x, theirs.y);
    expect(same_float(ours.scale.x, theirs.x) && same_float(ours.scale.y, theirs.y) &&
               ours.aspect_factor == theirs.aspect_factor,
           what);

    // The scaling's steps.
    const uint32_t iw = 1 + rnd(2000), ih = 1 + rnd(1200);
    const uint32_t ow = rnd(3) ? iw + rnd(6000) : 1 + rnd(4000), oh = rnd(3) ? ih + rnd(4000) : 1 + rnd(3000);
    const auto steps = scaling_steps({iw, ih}, {ow, oh});
    const auto nsteps = nxr_ref::steps(iw, ih, ow, oh);
    bool same = steps.size() == nsteps.size();
    for (size_t i = 0; same && i < steps.size(); ++i) {
      same = steps[i].width == nsteps[i].first && steps[i].height == nsteps[i].second;
    }
    std::snprintf(what, sizeof(what), "steps %ux%u to %ux%u", iw, ih, ow, oh);
    expect(same, what);

    // The sharpness for a filter.
    const int filter = int(rnd(3));
    const float sharpnesses[] = {-1.0f, 0.0f, 1.0f, 1.5f, -0.25f, rndf(0.0f, 1.0f)};
    const float sharpness = sharpnesses[rnd(6)];
    nxr_ref::init_scaling(filter, sharpness);
    float rcas, nis, cas;
    bool active;
    nxr_ref::scaling_values(rcas, nis, cas, active);
    const Sharpening s = sharpening_for(Filter(filter), sharpness);
    std::snprintf(what, sizeof(what), "sharpness of filter %d at %g", filter, sharpness);
    expect(same_float(s.rcas_stops, rcas) && same_float(s.nis, nis) && same_float(s.cas, cas) && s.active == active,
           what);

    // The letterbox: ComposePicture's area for a picture in a window.
    nxr_ref::reset();
    nxr_ref::init_gamma(false);
    const uint32_t pw = 1 + rnd(2000), ph = 1 + rnd(1200), ww = 1 + rnd(4000), wh = 1 + rnd(2500);
    const int front = nxr_ref::external_texture(pw, ph, nxr_ref::Format::kRgba8);
    const int window = nxr_ref::external_texture(ww, wh, nxr_ref::Format::kRgba8);
    nxr_ref::compose(front, pw, ph, 6, 0 | 1 << 3 | 2 << 6 | 3 << 9, window, ww, wh);
    int32_t area[4];
    nxr_ref::present_area(area);
    const Rect box = letterbox(ww, wh, pw, ph);
    std::snprintf(what, sizeof(what), "letterbox %ux%u in %ux%u", pw, ph, ww, wh);
    expect(box.x == area[0] && box.y == area[1] && int32_t(box.width) == area[2] && int32_t(box.height) == area[3],
           what);

    // The present modes.
    const char* modes[] = {"", "vsync", "mailbox", "immediate", "fifo", "VSYNC"};
    const std::string mode = modes[rnd(6)];
    const int vsync = int(rnd(3)) - 1;
    const bool force = rnd(4) == 0;
    const bool mailbox = rnd(2) == 0;
    expect(wanted_present_mode(vsync, force, mode) == nxr_ref::wanted_present_mode(vsync, force, mode),
           "wanted present mode");
    expect(present_modes_for(mode, mailbox) == nxr_ref::present_modes_for(mode, mailbox), "present modes");

    // NVIDIA's constants.
    const float nis_sharp = rnd(4) ? rndf(-0.5f, 1.5f) : float(rnd(2));
    const uint32_t tw = iw + rnd(3) * rnd(100), th = ih + rnd(3) * rnd(100);
    const uint32_t sw = rnd(3) ? std::min(iw * 2, iw + rnd(iw + 1)) : 1 + rnd(4000);
    const uint32_t sh = rnd(3) ? std::min(ih * 2, ih + rnd(ih + 1)) : 1 + rnd(3000);
    NisConfig ours_nis{};
    uint8_t theirs_nis[112];
    const bool a = nis_scaler_config(ours_nis, nis_sharp, {iw, ih}, {tw, th}, {sw, sh});
    const bool b = nxr_ref::nis_scaler(theirs_nis, nis_sharp, iw, ih, tw, th, sw, sh);
    expect(a == b && std::memcmp(&ours_nis, theirs_nis, 112) == 0, "NVScalerUpdateConfig");
    NisConfig ours_sharpen{};
    const bool c = nis_sharpen_config(ours_sharpen, nis_sharp, {iw, ih}, {tw, th});
    const bool d = nxr_ref::nis_sharpen(theirs_nis, nis_sharp, iw, ih, tw, th);
    expect(c == d && std::memcmp(&ours_sharpen, theirs_nis, 112) == 0, "NVSharpenUpdateConfig");
  }
  expect(std::memcmp(kNisCoefScale, nxr_ref::nis_coef_scale(), sizeof(kNisCoefScale)) == 0, "coef_scale");
  expect(std::memcmp(kNisCoefUsm, nxr_ref::nis_coef_usm(), sizeof(kNisCoefUsm)) == 0, "coef_usm");
  const NisArch arches[3] = {NisArch::kNvidia, NisArch::kAmd, NisArch::kIntel};
  const int nvidia_arch[3] = {0, 1, 2};  // NISGPUArchitecture: NVIDIA_Generic, AMD_Generic, Intel_Generic
  for (int i = 0; i < 3; ++i) {
    for (bool scaler : {true, false}) {
      uint32_t w, h, t;
      nxr_ref::nis_optimizer(nvidia_arch[i], scaler, w, h, t);
      const NisBlocks b = nis_blocks(arches[i], scaler);
      expect(b.block_width == w && b.block_height == h && b.threads == t, "NISOptimizer");
    }
  }
  expect(nis_arch_for_vendor(0x10DE) == NisArch::kNvidia && nis_arch_for_vendor(0x1002) == NisArch::kAmd &&
             nis_arch_for_vendor(0x8086) == NisArch::kIntel,
         "NIS vendors");
  // DiligentCore's choice of a mode (SwapChainVkImpl.cpp, read by hand: the first wanted one the surface has).
  const std::vector<VkPresentModeKHR> all = {VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR,
                                             VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_FIFO_RELAXED_KHR};
  const std::vector<VkPresentModeKHR> fifo_only = {VK_PRESENT_MODE_FIFO_KHR};
  expect(pick_present_mode({}, false, all) == VK_PRESENT_MODE_MAILBOX_KHR, "default mode without V-Sync");
  expect(pick_present_mode({}, true, all) == VK_PRESENT_MODE_FIFO_RELAXED_KHR, "default mode with V-Sync");
  expect(pick_present_mode({VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR}, false, fifo_only) ==
             VK_PRESENT_MODE_FIFO_KHR,
         "FIFO when none is there");
  expect(pick_present_mode({VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR}, false,
                           {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_FIFO_KHR}) == VK_PRESENT_MODE_MAILBOX_KHR,
         "the first wanted the surface has");
  std::printf("rules: %u rounds\n", rounds);
}

// ---------------------------------------------------------------------------------------------------------------
// The GPU.

// The test's own time, for a round of many tests. What hangs in our code is ended by `end_in`. A process that stands within
// the driver is left alone, for if it is ended it can stay until the PC restarts: run.py goes on without it.
std::mutex g_card_lock;
const backend::Device* g_card = nullptr;  // the last one made
bool g_card_ends = false;                 // it is being destroyed, so nobody can ask it
void end_in(std::chrono::seconds most) {
  std::thread([most] {
    std::this_thread::sleep_for(most);
    std::printf("FAIL the test is not through after %lld s, %llu checks so far\n", (long long)most.count(), (unsigned long long)g_checks);
    backend::pretend_comes_back();
    std::this_thread::sleep_for(std::chrono::seconds(5));
    const std::lock_guard<std::mutex> hold(g_card_lock);
    if (g_card_ends || (g_card && g_card->stands())) {
      std::printf("a call stands within the driver, so nobody ends this process\n");
      return;
    }
#if defined(_WIN32)
    TerminateProcess(GetCurrentProcess(), 1);
#endif
    std::_Exit(1);
  }).detach();
}
void this_card(const backend::Device* device, bool ends) {
  const std::lock_guard<std::mutex> hold(g_card_lock);
  g_card = device;
  g_card_ends = ends;
}

struct Gpu {
  backend::Instance instance;
  backend::Surface surface;
  backend::Device device;
  backend::Allocator allocator;
  backend::CommandPool pool;
#if defined(_WIN32)
  HWND hwnd = nullptr;
#endif
  bool windowed = false;

  // `words`: another card (backend/pretend.h), beside those of BF_TEST_CARD.
  bool create(std::string& error, const char* words = "") {
    backend::InstanceConfig ic;
    other_card(ic);
    if (*words) ic.pretend += (ic.pretend.empty() ? "" : ",") + std::string(words);
    if (!instance.create(ic, &error)) return false;
#if defined(_WIN32)
    HINSTANCE module = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = module;
    wc.lpszClassName = L"bf_present_test";
    RegisterClassW(&wc);
    RECT r{0, 0, 640, 360};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    // No WS_VISIBLE and no ShowWindow: the window is never on the screen.
    hwnd = CreateWindowExW(WS_EX_NOACTIVATE, wc.lpszClassName, L"bf present test", WS_OVERLAPPEDWINDOW, 0, 0,
                           r.right - r.left, r.bottom - r.top, nullptr, nullptr, module, nullptr);
    if (hwnd) {
      backend::Window w;
      w.kind = backend::WindowKind::kWin32;
      w.display = module;
      w.window = hwnd;
      windowed = surface.create(instance, w, &error);
    }
#endif
    backend::DeviceConfig dc;
    dc.surface = windowed ? &surface : nullptr;
    if (!device.create(instance, dc, &error)) return false;
    this_card(&device, false);
    if (!allocator.create(device)) {
      error = "allocator";
      return false;
    }
    return pool.create(device, device.graphics);
  }
  void destroy() {
    this_card(nullptr, true);
    pool.destroy();
    allocator.destroy();
    device.destroy();
    this_card(nullptr, false);
    surface.destroy();
#if defined(_WIN32)
    if (hwnd) DestroyWindow(hwnd);
#endif
    instance.destroy();
  }
};

struct Img {
  backend::Image image;
  VkImageView view = VK_NULL_HANDLE;
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  uint32_t width = 0, height = 0;
  VkFormat format = VK_FORMAT_UNDEFINED;
};

uint32_t texel_bytes(VkFormat f) {
  switch (f) {
    case VK_FORMAT_R16G16B16A16_SFLOAT: return 8;
    case VK_FORMAT_R32G32B32A32_SFLOAT: return 16;
    default: return 4;
  }
}

bool make_image(Gpu& g, Img& out, uint32_t width, uint32_t height, VkFormat format, bool storage) {
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = format;
  info.extent = {width, height, 1};
  info.mipLevels = 1;
  info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  if (format != VK_FORMAT_R32_UINT && format != VK_FORMAT_A2B10G10R10_UNORM_PACK32) {
    info.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  }
  if (storage) info.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
  if (!g.allocator.make_image(info, backend::MemoryUse::kDevice, out.image)) return false;
  VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  vi.image = out.image.handle;
  vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vi.format = format;
  vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (g.device.fn.vkCreateImageView(g.device.handle, &vi, nullptr, &out.view) != VK_SUCCESS) return false;
  out.width = width;
  out.height = height;
  out.format = format;
  out.layout = VK_IMAGE_LAYOUT_UNDEFINED;
  return true;
}

void destroy_image(Gpu& g, Img& img) {
  if (img.view) g.device.fn.vkDestroyImageView(g.device.handle, img.view, nullptr);
  if (img.image.handle) g.allocator.destroy(img.image);
  img = Img();
}

// A full barrier and the image's move to `layout`.
void to_layout(Gpu& g, VkCommandBuffer cmd, Img& img, VkImageLayout layout) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
  b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
  b.oldLayout = img.layout;
  b.newLayout = layout;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = img.image.handle;
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  g.device.fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0,
                                   nullptr, 0, nullptr, 1, &b);
  img.layout = layout;
}

// Copies `bytes` into the image in `cmd` through `staging` (kept by the caller until the submit passed).
void record_upload(Gpu& g, VkCommandBuffer cmd, Img& img, const std::vector<uint8_t>& bytes,
                   std::vector<backend::Buffer>& staging) {
  backend::Buffer buffer;
  if (!g.allocator.make_buffer(bytes.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, backend::MemoryUse::kUpload, buffer)) {
    expect(false, "staging buffer");
    return;
  }
  std::memcpy(buffer.data(), bytes.data(), bytes.size());
  g.allocator.flush(buffer.memory);
  to_layout(g, cmd, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  VkBufferImageCopy copy{};
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = {img.width, img.height, 1};
  g.device.fn.vkCmdCopyBufferToImage(cmd, buffer.handle, img.image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                     &copy);
  staging.push_back(buffer);
}

void finish(Gpu& g, VkCommandBuffer cmd, std::vector<backend::Buffer>& staging) {
  const uint64_t point = g.pool.submit(cmd);
  expect(point && g.device.graphics.wait(point), "submit");
  for (backend::Buffer& b : staging) g.allocator.destroy(b);
  staging.clear();
}

void upload(Gpu& g, Img& img, const std::vector<uint8_t>& bytes, VkImageLayout after) {
  std::vector<backend::Buffer> staging;
  VkCommandBuffer cmd = g.pool.begin();
  record_upload(g, cmd, img, bytes, staging);
  to_layout(g, cmd, img, after);
  finish(g, cmd, staging);
}

std::vector<uint8_t> read_back(Gpu& g, Img& img) {
  const VkDeviceSize size = VkDeviceSize(img.width) * img.height * texel_bytes(img.format);
  backend::Buffer buffer;
  std::vector<uint8_t> out;
  if (!g.allocator.make_buffer(size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, backend::MemoryUse::kReadback, buffer)) {
    expect(false, "readback buffer");
    return out;
  }
  VkCommandBuffer cmd = g.pool.begin();
  const VkImageLayout before = img.layout;
  to_layout(g, cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
  VkBufferImageCopy copy{};
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = {img.width, img.height, 1};
  g.device.fn.vkCmdCopyImageToBuffer(cmd, img.image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer.handle, 1,
                                     &copy);
  if (before != VK_IMAGE_LAYOUT_UNDEFINED) to_layout(g, cmd, img, before);
  std::vector<backend::Buffer> none;
  finish(g, cmd, none);
  g.allocator.invalidate(buffer.memory);
  out.assign(buffer.data(), buffer.data() + size);
  g.allocator.destroy(buffer);
  return out;
}

// ---------------------------------------------------------------------------------------------------------------
// NativeXRenderer's record, run with its shaders as DiligentCore runs them.

// blit.cpp's Constants.
struct NxrBlitConstants {
  int32_t source_origin[4];
  int32_t target_origin[4];
  int32_t options[4];
  float scale[4];
  int32_t gamma[4];
  int32_t depth[4];
  float fill[4];
};

class Reference {
 public:
  bool create(Gpu& g, const std::string& dir) {
    g_ = &g;
    const auto& fn = g.device.fn;
    const VkDevice d = g.device.handle;
    auto module = [&](const char* name, VkShaderModule& out) {
      const std::vector<uint32_t> words = read_spirv(dir + "/" + name + ".spv");
      VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
      info.codeSize = words.size() * 4;
      info.pCode = words.data();
      if (words.empty() || fn.vkCreateShaderModule(d, &info, nullptr, &out) != VK_SUCCESS) {
        std::printf("FAIL NativeXRenderer's %s\n", name);
        return false;
      }
      modules_.push_back(out);
      return true;
    };
    bool ok = module("blit.vert", blit_vs_) && module("blit_color.frag", color_fs_) &&
              module("blit_scaled.frag", scaled_fs_) && module("blit_gamma.frag", gamma_fs_) &&
              module("scaling.vert", scaling_vs_) && module("easu.frag", easu_fs_) && module("rcas.frag", rcas_fs_) &&
              module("cas.frag", cas_fs_) && module("nis_scaler.comp", scaler_cs_) &&
              module("nis_sharpen.comp", sharpen_cs_) && module("overlay.vert", overlay_vs_) &&
              module("overlay.frag", overlay_fs_);
    if (!ok) return false;
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = si.minFilter = VK_FILTER_LINEAR;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxLod = 3.402823466e38f;
    fn.vkCreateSampler(d, &si, nullptr, &linear_);
    si.magFilter = si.minFilter = VK_FILTER_NEAREST;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    fn.vkCreateSampler(d, &si, nullptr, &point_);
    // The layouts of NativeXRenderer's shaders: blit (source 0, ramp 2), scaling (source 1), NIS (sampler 1, input
    // 2, output 3, coefficients 4 and 5), overlay (texture 1).
    blit_set_ = set_layout({{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &linear_, VK_SHADER_STAGE_FRAGMENT_BIT},
                            {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &point_, VK_SHADER_STAGE_FRAGMENT_BIT}});
    scaling_set_ = set_layout({{1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &linear_, VK_SHADER_STAGE_FRAGMENT_BIT}});
    nis_set_ = set_layout({{1, VK_DESCRIPTOR_TYPE_SAMPLER, &linear_, VK_SHADER_STAGE_COMPUTE_BIT},
                           {2, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, nullptr, VK_SHADER_STAGE_COMPUTE_BIT},
                           {3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, nullptr, VK_SHADER_STAGE_COMPUTE_BIT},
                           {4, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, nullptr, VK_SHADER_STAGE_COMPUTE_BIT},
                           {5, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, nullptr, VK_SHADER_STAGE_COMPUTE_BIT}});
    overlay_set_ = set_layout({{1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &linear_, VK_SHADER_STAGE_FRAGMENT_BIT}});
    blit_layout_ = pipeline_layout(blit_set_, VK_SHADER_STAGE_FRAGMENT_BIT, sizeof(NxrBlitConstants));
    scaling_layout_ = pipeline_layout(scaling_set_, VK_SHADER_STAGE_FRAGMENT_BIT, 48);
    nis_layout_ = pipeline_layout(nis_set_, VK_SHADER_STAGE_COMPUTE_BIT, 112);
    overlay_layout_ = pipeline_layout(overlay_set_, VK_SHADER_STAGE_VERTEX_BIT, 16);
    for (int s = 0; s < 2; ++s) {
      VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
      info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
      info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
      info.stage.module = s ? scaler_cs_ : sharpen_cs_;
      info.stage.pName = "main";
      info.layout = nis_layout_;
      if (fn.vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &info, nullptr, &nis_[s]) != VK_SUCCESS) return false;
    }
    VkDescriptorPoolSize sizes[4] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8192},
                                     {VK_DESCRIPTOR_TYPE_SAMPLER, 1024},
                                     {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 4096},
                                     {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1024}};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.maxSets = 8192;
    pi.poolSizeCount = 4;
    pi.pPoolSizes = sizes;
    if (fn.vkCreateDescriptorPool(d, &pi, nullptr, &pool_) != VK_SUCCESS) return false;
    // NIS's coefficients from NVIDIA's tables.
    auto coef = [&](const float* data, Img& img) {
      make_image(g, img, 2, 64, VK_FORMAT_R32G32B32A32_SFLOAT, false);
      std::vector<uint8_t> bytes(64 * 8 * 4);
      std::memcpy(bytes.data(), data, bytes.size());
      upload(g, img, bytes, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    };
    coef(nxr_ref::nis_coef_scale(), coef_scale_);
    coef(nxr_ref::nis_coef_usm(), coef_usm_);
    return true;
  }

  void destroy() {
    if (!g_) return;
    const auto& fn = g_->device.fn;
    const VkDevice d = g_->device.handle;
    clear_round();
    destroy_image(*g_, coef_scale_);
    destroy_image(*g_, coef_usm_);
    for (auto& [k, p] : pipelines_) fn.vkDestroyPipeline(d, p, nullptr);
    for (VkPipeline p : nis_) fn.vkDestroyPipeline(d, p, nullptr);
    for (auto& [f, p] : passes_) fn.vkDestroyRenderPass(d, p, nullptr);
    fn.vkDestroyDescriptorPool(d, pool_, nullptr);
    for (VkPipelineLayout l : {blit_layout_, scaling_layout_, nis_layout_, overlay_layout_})
      fn.vkDestroyPipelineLayout(d, l, nullptr);
    for (VkDescriptorSetLayout l : {blit_set_, scaling_set_, nis_set_, overlay_set_})
      fn.vkDestroyDescriptorSetLayout(d, l, nullptr);
    fn.vkDestroySampler(d, linear_, nullptr);
    fn.vkDestroySampler(d, point_, nullptr);
    for (VkShaderModule m : modules_) fn.vkDestroyShaderModule(d, m, nullptr);
    g_ = nullptr;
  }

  // The test's own image for a record texture (the front buffer, the window).
  void bind(int id, Img* img) { images_[id] = img; }

  // Runs the record's ops from `from` on, then waits.
  void run(const nxr_ref::Recording& rec, size_t from) {
    Gpu& g = *g_;
    std::vector<backend::Buffer> staging;
    VkCommandBuffer cmd = g.pool.begin();
    for (size_t i = from; i < rec.ops.size(); ++i) execute(cmd, rec, rec.ops[i], staging);
    finish(g, cmd, staging);
    const auto& fn = g.device.fn;
    for (VkFramebuffer f : framebuffers_) fn.vkDestroyFramebuffer(g.device.handle, f, nullptr);
    framebuffers_.clear();
    for (auto& [k, b] : buffers_) g.allocator.destroy(b);
    buffers_.clear();
    fn.vkResetDescriptorPool(g.device.handle, pool_, 0);
  }

  // The images the record made this round go.
  void clear_round() {
    for (Img& img : owned_) destroy_image(*g_, img);
    owned_.clear();
    images_.clear();
  }

 private:
  struct Binding {
    uint32_t binding;
    VkDescriptorType type;
    const VkSampler* sampler;
    VkShaderStageFlags stages;
  };
  VkDescriptorSetLayout set_layout(std::vector<Binding> list) {
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    for (const Binding& b : list) {
      VkDescriptorSetLayoutBinding x{};
      x.binding = b.binding;
      x.descriptorType = b.type;
      x.descriptorCount = 1;
      x.stageFlags = b.stages;
      x.pImmutableSamplers = b.sampler;
      bindings.push_back(x);
    }
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = uint32_t(bindings.size());
    info.pBindings = bindings.data();
    VkDescriptorSetLayout out = VK_NULL_HANDLE;
    g_->device.fn.vkCreateDescriptorSetLayout(g_->device.handle, &info, nullptr, &out);
    return out;
  }
  VkPipelineLayout pipeline_layout(VkDescriptorSetLayout set, VkShaderStageFlags stages, uint32_t bytes) {
    const VkPushConstantRange range{stages, 0, bytes};
    VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    info.setLayoutCount = 1;
    info.pSetLayouts = &set;
    info.pushConstantRangeCount = 1;
    info.pPushConstantRanges = &range;
    VkPipelineLayout out = VK_NULL_HANDLE;
    g_->device.fn.vkCreatePipelineLayout(g_->device.handle, &info, nullptr, &out);
    return out;
  }
  VkRenderPass render_pass(VkFormat format) {
    VkRenderPass& pass = passes_[format];
    if (pass) return pass;
    VkAttachmentDescription a{};
    a.format = format;
    a.samples = VK_SAMPLE_COUNT_1_BIT;
    a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a.initialLayout = a.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    const VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &ref;
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = 1;
    info.pAttachments = &a;
    info.subpassCount = 1;
    info.pSubpasses = &sub;
    g_->device.fn.vkCreateRenderPass(g_->device.handle, &info, nullptr, &pass);
    return pass;
  }
  // DiligentCore's pipeline for NativeXRenderer's pass: a triangle list, no culling, the scissor on, no depth; the
  // overlay with Dear ImGui's vertices and its blending.
  VkPipeline pipeline(int kind, VkShaderModule vs, VkShaderModule fs, VkPipelineLayout layout, VkFormat format,
                      bool overlay) {
    VkPipeline& made = pipelines_[{kind, format}];
    if (made) return made;
    VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                                 {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fs;
    stages[1].pName = "main";
    const VkVertexInputBindingDescription binding{0, 20, VK_VERTEX_INPUT_RATE_VERTEX};
    const VkVertexInputAttributeDescription attributes[3] = {{0, 0, VK_FORMAT_R32G32_SFLOAT, 0},
                                                             {1, 0, VK_FORMAT_R32G32_SFLOAT, 8},
                                                             {2, 0, VK_FORMAT_R8G8B8A8_UNORM, 16}};
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    if (overlay) {
      vi.vertexBindingDescriptionCount = 1;
      vi.pVertexBindingDescriptions = &binding;
      vi.vertexAttributeDescriptionCount = 3;
      vi.pVertexAttributeDescriptions = attributes;
    }
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    VkPipelineColorBlendAttachmentState cb{};
    cb.colorWriteMask = 0xF;
    if (overlay) {
      cb.blendEnable = VK_TRUE;
      cb.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
      cb.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
      cb.colorBlendOp = VK_BLEND_OP_ADD;
      cb.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
      cb.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
      cb.alphaBlendOp = VK_BLEND_OP_ADD;
    }
    VkPipelineColorBlendStateCreateInfo cbs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cbs.attachmentCount = 1;
    cbs.pAttachments = &cb;
    const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dy.dynamicStateCount = 2;
    dy.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &vi;
    info.pInputAssemblyState = &ia;
    info.pViewportState = &vp;
    info.pRasterizationState = &rs;
    info.pMultisampleState = &ms;
    info.pDepthStencilState = &ds;
    info.pColorBlendState = &cbs;
    info.pDynamicState = &dy;
    info.layout = layout;
    info.renderPass = render_pass(format);
    g_->device.fn.vkCreateGraphicsPipelines(g_->device.handle, VK_NULL_HANDLE, 1, &info, nullptr, &made);
    return made;
  }

  static VkFormat vk_format(nxr_ref::Format f) {
    switch (f) {
      case nxr_ref::Format::kRgba16f: return VK_FORMAT_R16G16B16A16_SFLOAT;
      case nxr_ref::Format::kR32ui: return VK_FORMAT_R32_UINT;
      case nxr_ref::Format::kRgba8: return VK_FORMAT_R8G8B8A8_UNORM;
      case nxr_ref::Format::kRgba32f: return VK_FORMAT_R32G32B32A32_SFLOAT;
      default: return VK_FORMAT_UNDEFINED;
    }
  }

  Img* image(const nxr_ref::Recording& rec, int id) {
    auto found = images_.find(id);
    if (found != images_.end()) return found->second;
    const nxr_ref::Texture& t = rec.textures[size_t(id)];
    owned_.emplace_back();
    Img& img = owned_.back();
    const VkFormat f = vk_format(t.format);
    if (!make_image(*g_, img, t.width, t.height, f, f != VK_FORMAT_R32_UINT)) expect(false, "a record's image");
    images_[id] = &img;
    return &img;
  }

  VkDescriptorSet allocate(VkDescriptorSetLayout layout) {
    VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    info.descriptorPool = pool_;
    info.descriptorSetCount = 1;
    info.pSetLayouts = &layout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    g_->device.fn.vkAllocateDescriptorSets(g_->device.handle, &info, &set);
    return set;
  }
  void write(VkDescriptorSet set, uint32_t binding, VkDescriptorType type, VkImageView view, VkImageLayout layout) {
    VkDescriptorImageInfo image{VK_NULL_HANDLE, view, layout};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = set;
    w.dstBinding = binding;
    w.descriptorCount = 1;
    w.descriptorType = type;
    w.pImageInfo = &image;
    g_->device.fn.vkUpdateDescriptorSets(g_->device.handle, 1, &w, 0, nullptr);
  }
  // DiligentCore's: the render pass on the whole target, the viewport flipped in y, the scissor.
  bool begin(VkCommandBuffer cmd, Img& target, const nxr_ref::Rect& viewport, int32_t left, int32_t top,
             int32_t right, int32_t bottom) {
    const auto& fn = g_->device.fn;
    left = std::max(left, 0), top = std::max(top, 0);
    right = std::min(right, int32_t(target.width)), bottom = std::min(bottom, int32_t(target.height));
    if (right <= left || bottom <= top) return false;
    VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fb.renderPass = render_pass(target.format);
    fb.attachmentCount = 1;
    fb.pAttachments = &target.view;
    fb.width = target.width;
    fb.height = target.height;
    fb.layers = 1;
    VkFramebuffer f = VK_NULL_HANDLE;
    fn.vkCreateFramebuffer(g_->device.handle, &fb, nullptr, &f);
    framebuffers_.push_back(f);
    VkRenderPassBeginInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    info.renderPass = fb.renderPass;
    info.framebuffer = f;
    info.renderArea = {{0, 0}, {target.width, target.height}};
    fn.vkCmdBeginRenderPass(cmd, &info, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport v{float(viewport.x), float(viewport.y) + float(viewport.height), float(viewport.width),
                 -float(viewport.height), 0.0f, 1.0f};
    fn.vkCmdSetViewport(cmd, 0, 1, &v);
    const VkRect2D s{{left, top}, {uint32_t(right - left), uint32_t(bottom - top)}};
    fn.vkCmdSetScissor(cmd, 0, 1, &s);
    return true;
  }

  void execute(VkCommandBuffer cmd, const nxr_ref::Recording& rec, const nxr_ref::Op& op,
               std::vector<backend::Buffer>& staging) {
    Gpu& g = *g_;
    const auto& fn = g.device.fn;
    switch (op.kind) {
      case nxr_ref::OpKind::kCreate: {
        Img* img = image(rec, op.texture);
        const nxr_ref::Texture& t = rec.textures[size_t(op.texture)];
        if (!t.init.empty()) {
          record_upload(g, cmd, *img, t.init, staging);
          to_layout(g, cmd, *img, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
        return;
      }
      case nxr_ref::OpKind::kUpdate: {
        Img* img = image(rec, op.texture);
        record_upload(g, cmd, *img, op.data, staging);
        to_layout(g, cmd, *img, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        return;
      }
      case nxr_ref::OpKind::kClear: {
        Img* img = image(rec, op.texture);
        to_layout(g, cmd, *img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkClearColorValue c;
        std::memcpy(c.float32, op.color, sizeof(op.color));
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        fn.vkCmdClearColorImage(cmd, img->image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &c, 1, &range);
        return;
      }
      case nxr_ref::OpKind::kBlit: {
        Img* source = image(rec, op.source);
        Img* target = image(rec, op.texture);
        Img* ramp = op.ramp >= 0 ? image(rec, op.ramp) : nullptr;
        to_layout(g, cmd, *source, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        if (ramp) to_layout(g, cmd, *ramp, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        to_layout(g, cmd, *target, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        const VkShaderModule fs = op.blit == nxr_ref::BlitKind::kColor         ? color_fs_
                                  : op.blit == nxr_ref::BlitKind::kColorScaled ? scaled_fs_
                                                                               : gamma_fs_;
        const VkPipeline pipe = pipeline(10 + int(op.blit), blit_vs_, fs, blit_layout_, target->format, false);
        const VkDescriptorSet set = allocate(blit_set_);
        write(set, 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, source->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        if (ramp) {
          write(set, 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, ramp->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
        NxrBlitConstants c{};
        c.source_origin[0] = op.from.x, c.source_origin[1] = op.from.y;
        c.source_origin[2] = int32_t(op.from.width), c.source_origin[3] = int32_t(op.from.height);
        c.target_origin[0] = op.to.x, c.target_origin[1] = op.to.y;
        c.options[1] = 1;
        c.options[2] = -1;
        c.options[3] = int32_t(op.swizzle);
        c.scale[0] = op.scale;
        c.gamma[0] = op.gamma_pwl ? 1 : 0;
        if (!begin(cmd, *target, op.to, op.to.x, op.to.y, op.to.x + int32_t(op.to.width),
                   op.to.y + int32_t(op.to.height))) {
          return;
        }
        fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, blit_layout_, 0, 1, &set, 0, nullptr);
        fn.vkCmdPushConstants(cmd, blit_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(c), &c);
        fn.vkCmdDraw(cmd, 3, 1, 0, 0);
        fn.vkCmdEndRenderPass(cmd);
        return;
      }
      case nxr_ref::OpKind::kDraw: {
        Img* source = image(rec, op.source);
        Img* target = image(rec, op.texture);
        to_layout(g, cmd, *source, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        to_layout(g, cmd, *target, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        const VkShaderModule fs = op.pass == nxr_ref::DrawPass::kEasu   ? easu_fs_
                                  : op.pass == nxr_ref::DrawPass::kRcas ? rcas_fs_
                                                                        : cas_fs_;
        const VkPipeline pipe = pipeline(int(op.pass), scaling_vs_, fs, scaling_layout_, target->format, false);
        const VkDescriptorSet set = allocate(scaling_set_);
        write(set, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, source->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        if (!begin(cmd, *target, op.viewport, op.scissor[0], op.scissor[1], op.scissor[2], op.scissor[3])) return;
        fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, scaling_layout_, 0, 1, &set, 0, nullptr);
        fn.vkCmdPushConstants(cmd, scaling_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 48, op.data.data());
        fn.vkCmdDraw(cmd, 3, 1, 0, 0);
        fn.vkCmdEndRenderPass(cmd);
        return;
      }
      case nxr_ref::OpKind::kDispatch: {
        Img* source = image(rec, op.source);
        Img* target = image(rec, op.texture);
        to_layout(g, cmd, *source, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        to_layout(g, cmd, *target, VK_IMAGE_LAYOUT_GENERAL);
        const VkDescriptorSet set = allocate(nis_set_);
        write(set, 2, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, source->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        write(set, 3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, target->view, VK_IMAGE_LAYOUT_GENERAL);
        write(set, 4, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, coef_scale_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        write(set, 5, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, coef_usm_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, nis_[op.scaler ? 1 : 0]);
        fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, nis_layout_, 0, 1, &set, 0, nullptr);
        fn.vkCmdPushConstants(cmd, nis_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, 112, op.data.data());
        fn.vkCmdDispatch(cmd, op.groups[0], op.groups[1], 1);
        return;
      }
      case nxr_ref::OpKind::kOverlay: {
        Img* texture = image(rec, op.source);
        Img* target = image(rec, op.texture);
        to_layout(g, cmd, *texture, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        to_layout(g, cmd, *target, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        auto buffer = [&](int index, VkBufferUsageFlags usage) {
          backend::Buffer& b = buffers_[index];
          if (!b.handle) {
            const std::vector<uint8_t>& bytes = rec.buffers[size_t(index)];
            g.allocator.make_buffer(bytes.size(), usage, backend::MemoryUse::kUpload, b);
            std::memcpy(b.data(), bytes.data(), bytes.size());
            g.allocator.flush(b.memory);
          }
          return b.handle;
        };
        const VkBuffer vertices = buffer(op.vertices, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        const VkBuffer indices = buffer(op.indices, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
        const VkPipeline pipe = pipeline(20, overlay_vs_, overlay_fs_, overlay_layout_, target->format, true);
        const VkDescriptorSet set = allocate(overlay_set_);
        write(set, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, texture->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        if (!begin(cmd, *target, op.viewport, op.scissor[0], op.scissor[1], op.scissor[2], op.scissor[3])) return;
        fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, overlay_layout_, 0, 1, &set, 0, nullptr);
        fn.vkCmdPushConstants(cmd, overlay_layout_, VK_SHADER_STAGE_VERTEX_BIT, 0, 16, op.data.data());
        const VkDeviceSize zero = 0;
        fn.vkCmdBindVertexBuffers(cmd, 0, 1, &vertices, &zero);
        fn.vkCmdBindIndexBuffer(cmd, indices, 0, VK_INDEX_TYPE_UINT16);
        fn.vkCmdDrawIndexed(cmd, op.index_count, 1, op.first_index, op.base_vertex, 0);
        fn.vkCmdEndRenderPass(cmd);
        return;
      }
    }
  }

  Gpu* g_ = nullptr;
  std::vector<VkShaderModule> modules_;
  VkShaderModule blit_vs_{}, color_fs_{}, scaled_fs_{}, gamma_fs_{}, scaling_vs_{}, easu_fs_{}, rcas_fs_{}, cas_fs_{},
      scaler_cs_{}, sharpen_cs_{}, overlay_vs_{}, overlay_fs_{};
  VkSampler linear_{}, point_{};
  VkDescriptorSetLayout blit_set_{}, scaling_set_{}, nis_set_{}, overlay_set_{};
  VkPipelineLayout blit_layout_{}, scaling_layout_{}, nis_layout_{}, overlay_layout_{};
  VkPipeline nis_[2] = {};
  VkDescriptorPool pool_{};
  std::map<VkFormat, VkRenderPass> passes_;
  std::map<std::pair<int, VkFormat>, VkPipeline> pipelines_;
  Img coef_scale_, coef_usm_;
  std::map<int, Img*> images_;
  std::deque<Img> owned_;  // a deque: images_ points into it, and a run may add images after others
  std::vector<VkFramebuffer> framebuffers_;
  std::map<int, backend::Buffer> buffers_;
};

// ---------------------------------------------------------------------------------------------------------------
// The chain.

uint32_t random_swizzle() {
  const uint32_t rgba = 0 | 1 << 3 | 2 << 6 | 3 << 9, bgra = 2 | 1 << 3 | 0 << 6 | 3 << 9;
  if (rnd(3) == 0) return rgba;
  if (rnd(2) == 0) return bgra;
  uint32_t s = 0;
  for (int i = 0; i < 4; ++i) s |= rnd(6) << (3 * i);
  return s;
}

// A ramp as a game sets one: each step no darker than the one before.
void smooth_ramp(GammaRamp& ramp) {
  const float power = rndf(0.7f, 1.5f);
  for (uint32_t i = 0; i < 256; ++i) {
    const uint32_t level = uint32_t(1023.0f * std::pow(float(i) / 255.0f, power));
    ramp.table[i] = level << 20 | level << 10 | level;
  }
  for (auto& e : ramp.pwl) {
    for (uint32_t& c : e) c = rnd(65473) | (rnd(1024) << 16);
  }
}

void random_ramp(GammaRamp& ramp) {
  for (uint32_t& t : ramp.table) t = rnd(4) ? uint32_t(g_rng()) & 0x3FFFFFFFu : uint32_t(g_rng());
  for (auto& e : ramp.pwl) {
    for (uint32_t& c : e) c = rnd(4) ? (rnd(65473) | (rnd(1024) << 16)) : uint32_t(g_rng());
  }
}

// The full screens that players have, which no test may switch this PC to: the 3D view that the menu's choices make of them
// (Balanced, Quality, Performance, 1280 x 720 in two steps, full size), and the filter: 0 CAS, 1 FSR 1, 2 NIS.
constexpr struct {
  uint32_t from[2], to[2];
  int filter;
} kScreens[] = {{{2259, 1271}, {3840, 2160}, 1}, {{2560, 1440}, {3840, 2160}, 1}, {{1920, 1080}, {3840, 2160}, 1},
                {{1280, 720}, {3840, 2160}, 1},  {{2259, 1271}, {3840, 2160}, 2}, {{3840, 2160}, {3840, 2160}, 0},
                {{1506, 847}, {2560, 1440}, 1},  {{1129, 635}, {1920, 1080}, 1},  {{2024, 847}, {3440, 1440}, 1},
                {{1280, 720}, {1920, 1200}, 1}};
// With 10 bits for the picture behind the ramp (ChainConfig::ten_bits): how many of a picture's bytes may be more than
// one step of 255 away from the original's.
constexpr double kMayBeBeyond = 0.0003;

// How far the pictures of one kind are from the original's, over all rounds.
struct Apart {
  uint64_t bytes = 0, off = 0, beyond = 0, frames = 0;  // beyond: by more than one step of 255
  int most = 0;
  int64_t sum = 0;

  void add(const std::vector<uint8_t>& ours, const std::vector<uint8_t>& theirs) {
    ++frames;
    bytes += ours.size();
    for (size_t i = 0; i < ours.size() && i < theirs.size(); ++i) {
      const int d = int(ours[i]) - int(theirs[i]);
      if (!d) continue;
      ++off;
      beyond += std::abs(d) > 1;
      sum += d;
      most = std::max(most, std::abs(d));
    }
  }
};

// A front buffer: noise, the hardest for every filter, or soft colours with edges, as a picture has them.
void fill_front(std::vector<uint8_t>& texels, uint32_t width, uint32_t height, bool ten_bit, bool noise) {
  if (noise) {
    for (uint8_t& b : texels) b = uint8_t(g_rng());
    return;
  }
  float wave[3][4];
  for (auto& w : wave) w[0] = rndf(0.002f, 0.08f), w[1] = rndf(0.002f, 0.08f), w[2] = rndf(0, 6.28f), w[3] = rndf(0.1f, 0.5f);
  const uint32_t edge_x = 1 + rnd(width), edge_y = 1 + rnd(height);
  for (uint32_t y = 0; y < height; ++y) {
    for (uint32_t x = 0; x < width; ++x) {
      uint32_t word = ten_bit ? 0xC0000000u : 0xFF000000u;
      for (int c = 0; c < 3; ++c) {
        const float* w = wave[c];
        float v = 0.5f + w[3] * std::sin(float(x) * w[0] + float(y) * w[1] + w[2]);
        if ((x / edge_x + y / edge_y) & 1) v = v * 0.4f + 0.1f;
        word |= ten_bit ? uint32_t(v * 1023.0f) << (10 * c) : uint32_t(v * 255.0f) << (8 * c);
      }
      std::memcpy(&texels[(size_t(y) * width + x) * 4], &word, 4);
    }
  }
}

// `only`: rounds of this filter alone, or of any (-1).
void test_chain(Gpu& g, Reference& ref, uint32_t rounds, int only = -1) {
  char what[320];
  std::map<std::string, Apart> apart;
  uint64_t straight = 0, stored = 0;
  uint64_t frames = 0, scaled = 0, gamma = 0, black = 0, nis_frames = 0, fsr_frames = 0, cas_frames = 0;
  uint64_t nis_wide = 0;
  // The modules for AMD's and Intel's cards take 256 threads at once in place of 128 and give the same picture. They run
  // on any card, so each kind has its share of the rounds.
  const NisArch arches[] = {nis_arch_for_vendor(g.device.properties.vendorID), NisArch::kAmd, NisArch::kIntel};
  for (uint32_t r = 0; r < rounds; ++r) {
    ChainConfig config;
    const auto* screen = r < std::size(kScreens) ? &kScreens[r] : nullptr;
    const int filter = screen ? screen->filter : only >= 0 ? only : int(rnd(3));
    if (only >= 0 && filter != only) continue;
    config.filter = Filter(filter);
    const float sharpnesses[] = {-1.0f, 0.0f, 1.0f, 0.5f, rndf(0.0f, 1.0f)};
    config.sharpness = sharpnesses[rnd(5)];
    // Alike: the window is as large as the picture, or larger on one side only. Without sharpening nothing is left to do
    // then but the ramp.
    const bool alike = !screen && rnd(5) == 0;
    if (alike && rnd(2)) config.sharpness = 0.0f;
    config.nis_arch = arches[rnd(3)];
    config.as_original = r % 3 == 0;
    config.ten_bits = r % 3 == 1;
    // In every other round the filter and the sharpness come when the chain is there already (D952).
    ChainConfig first = config;
    const bool later = rnd(2) == 0;
    if (later) first.filter = Filter(rnd(3)), first.sharpness = sharpnesses[rnd(5)], first.ten_bits = !config.ten_bits;
    Chain chain;
    std::string error;
    if (!chain.create(g.device, g.allocator, g.pool, first, &error)) {
      expect(false, error.c_str());
      return;
    }
    const bool other = first.filter != config.filter || first.sharpness != config.sharpness;
    expect(chain.set_scaling(config.filter, config.sharpness) == other, "the scaling is told as changed when it is");
    chain.set_ten_bits(config.ten_bits);
    nxr_ref::reset();
    nxr_ref::init_scaling(filter, config.sharpness);
    const bool reported = rnd(8) != 0;
    nxr_ref::init_gamma(reported);
    ref.clear_round();
    size_t done = 0;

    // The front buffer and the window.
    const uint32_t fw = screen ? screen->from[0] : 8 + rnd(400), fh = screen ? screen->from[1] : 8 + rnd(260);
    const bool ten_bit = rnd(3) == 0;
    const uint32_t guest_format = ten_bit ? (rnd(2) ? 7u : 54u) : 6u;
    Img front;
    make_image(g, front, fw, fh, ten_bit ? VK_FORMAT_A2B10G10R10_UNORM_PACK32 : VK_FORMAT_R8G8B8A8_UNORM, false);
    std::vector<uint8_t> texels(size_t(fw) * fh * 4);
    const bool noise = rnd(2) == 0;
    fill_front(texels, fw, fh, ten_bit, noise);
    upload(g, front, texels, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    const uint32_t scale = rnd(4);
    const uint32_t ww = screen       ? screen->to[0]
                        : alike      ? fw + (rnd(2) ? rnd(40) : 0)
                        : scale == 0 ? 8 + rnd(fw * 2)
                                     : fw + rnd(fw * (scale + 1)) + rnd(64);
    const uint32_t wh = screen       ? screen->to[1]
                        : alike      ? fh
                        : scale == 0 ? 8 + rnd(fh * 2)
                                     : fh + rnd(fh * (scale + 1)) + rnd(64);
    // In every other round compute passes may write the window's image, as with VK_IMAGE_USAGE_STORAGE_BIT.
    const bool storage = rnd(2) == 0;
    Img ours_target, ref_target;
    make_image(g, ours_target, ww, wh, VK_FORMAT_R8G8B8A8_UNORM, storage);
    make_image(g, ref_target, ww, wh, VK_FORMAT_R8G8B8A8_UNORM, false);
    const int front_id = nxr_ref::external_texture(fw, fh, nxr_ref::Format::kRgba8);
    const int target_id = nxr_ref::external_texture(ww, wh, nxr_ref::Format::kRgba8);
    ref.bind(front_id, &front);
    ref.bind(target_id, &ref_target);
    const uint32_t swizzle = random_swizzle();

    GammaRamp ramp;
    const auto new_ramp = [&] { noise ? random_ramp(ramp) : smooth_ramp(ramp); };
    new_ramp();
    ramp.version = 1 + rnd(5);
    const uint32_t count = 1 + rnd(3);
    for (uint32_t f = 0; f < count; ++f) {
      // A new ramp, the same with a new version, or as before.
      const uint32_t change = f ? rnd(3) : 0;
      if (change == 1) {
        new_ramp();
        ++ramp.version;
      } else if (change == 2) {
        ++ramp.version;
      }
      const bool no_front = !screen && rnd(12) == 0;
      if (reported) {
        chain.set_ramp(ramp);
        nxr_ref::set_ramp(ramp.table, ramp.pwl, ramp.version);
      }
      FrontBuffer fb{front.view, fw, fh, guest_format, swizzle};
      VkCommandBuffer cmd = g.pool.begin();
      // The window's image holds something loud, so that a texel which nothing wrote shows.
      to_layout(g, cmd, ours_target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
      const VkClearColorValue loud{{1.0f, 0.0f, 1.0f, 0.5f}};
      const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      g.device.fn.vkCmdClearColorImage(cmd, ours_target.image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &loud, 1, &all);
      to_layout(g, cmd, ours_target, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
      const Chain::Stats earlier = chain.stats();
      chain.compose(cmd, no_front ? nullptr : &fb,
                    {ours_target.view, ours_target.format, ww, wh, Before::kKept,
                     storage ? ours_target.image.handle : VK_NULL_HANDLE});
      const uint64_t point = g.pool.submit(cmd);
      expect(point && g.device.graphics.wait(point), "our submit");
      chain.close(point);
      nxr_ref::compose(no_front ? -1 : front_id, fw, fh, guest_format, swizzle, target_id, ww, wh);
      // The ramp's texels as NativeXRenderer uploads them (DisplayGamma::Update), when it did this frame.
      for (size_t i = done; i < nxr_ref::recording().ops.size(); ++i) {
        const nxr_ref::Op& op = nxr_ref::recording().ops[i];
        if (op.kind != nxr_ref::OpKind::kUpdate) continue;
        uint32_t texels4[4][256];
        ramp_texels(ramp, texels4);
        expect(op.data.size() == sizeof(texels4) && std::memcmp(op.data.data(), texels4, sizeof(texels4)) == 0,
               "the ramp's texels");
      }
      ref.run(nxr_ref::recording(), done);
      done = nxr_ref::recording().ops.size();
      const std::vector<uint8_t> a = read_back(g, ours_target), b = read_back(g, ref_target);
      // What this frame went through, and how far it may be from the original's.
      const Chain::Stats& now = chain.stats();
      const bool filtered = now.scaled > earlier.scaled, alone = now.straight > earlier.straight;
      const bool floats = !config.ten_bits || ten_bit || !reported || no_front;
      const char* const names[] = {"CAS", "FSR", "NIS"};
      std::string kind = config.as_original ? "as the original" : no_front ? "black" : alone ? "straight" : "";
      if (kind.empty()) {
        kind = std::string(filtered ? names[filter] : "stretched") + (floats ? ", floats" : ", 10 bits");
        if (!floats) kind += noise ? ", noise" : ", a picture";
      }
      // Mesa's software card rounds a few of the ramp's values the other way when the picture goes straight into the window in one
      // pass: 1 of 255, in 1 of 400 bytes at the most. AMD's driver on Linux and NVIDIA's on Windows have none of it.
      const bool software = g.device.driver_id == VK_DRIVER_ID_MESA_LLVMPIPE;
      Apart one;
      one.add(a, b);
      const int may = kind.find("10 bits") != std::string::npos                       ? 255
                      : software && kind == "straight" && one.off * 100 <= one.bytes ? 1
                                                                                      : 0;
      Apart& of_kind = apart[kind];
      of_kind.add(a, b);
      std::snprintf(what, sizeof(what),
                    "round %u frame %u: %ux%u (format %u) into %ux%u, filter %d sharpness %g, ramp %s, %s%s: %llu bytes "
                    "differ, the most by %d",
                    r, f, fw, fh, guest_format, ww, wh, filter, config.sharpness, reported ? "on" : "off", kind.c_str(),
                    now.stored > earlier.stored ? ", stored" : "", (unsigned long long)one.off, one.most);
      expect(a.size() == b.size() && one.most <= may, what);
      straight += alone;
      stored += now.stored - earlier.stored;
      int32_t area[4];
      nxr_ref::present_area(area);
      const Rect& ours_area = chain.present_area();
      expect(ours_area.x == area[0] && ours_area.y == area[1] && int32_t(ours_area.width) == area[2] &&
                 int32_t(ours_area.height) == area[3],
             "present area");
      ++frames;
      black += no_front;
    }
    scaled += chain.stats().scaled;
    gamma += chain.stats().gamma;
    if (filter == 1) fsr_frames += chain.stats().scaled;
    if (filter == 2) nis_frames += chain.stats().scaled;
    if (filter == 2 && nis_blocks(config.nis_arch, true).threads == 256) nis_wide += chain.stats().scaled;
    if (filter == 0) cas_frames += chain.stats().scaled;
    g.device.graphics.wait_idle();
    chain.destroy();
    ref.clear_round();
    destroy_image(g, front);
    destroy_image(g, ours_target);
    destroy_image(g, ref_target);
  }
  std::printf("chain: %llu frames, %llu through the ramp, %llu scaled by a filter (FSR %llu, NIS %llu of which %llu with "
              "AMD's and Intel's modules, CAS %llu), %llu black\n",
              (unsigned long long)frames, (unsigned long long)gamma, (unsigned long long)scaled,
              (unsigned long long)fsr_frames, (unsigned long long)nis_frames, (unsigned long long)nis_wide,
              (unsigned long long)cas_frames, (unsigned long long)black);
  std::printf("  %llu straight into the window, %llu written into it by NIS itself\n", (unsigned long long)straight,
              (unsigned long long)stored);
  for (const auto& [kind, x] : apart) {
    const double bytes = x.bytes ? double(x.bytes) : 1.0;
    std::printf("  %-27s %4llu frames, %6.3f%% of the bytes are off, %.4f%% by more than 1 of 255, the most by %d, %+.5f in the "
                "mean\n", kind.c_str(), (unsigned long long)x.frames, 100.0 * double(x.off) / bytes,
                100.0 * double(x.beyond) / bytes, x.most, double(x.sum) / bytes);
    if (kind.find("a picture") != std::string::npos) expect(double(x.beyond) <= kMayBeBeyond * bytes, "10 bits: too far away");
  }
}

// ---------------------------------------------------------------------------------------------------------------
// The overlay.

// The few functions of Dear ImGui that imgui.h does not define inline and the test's frames need (the SDK's own are in
// imgui.cpp and imgui_draw.cpp, which are not built here). Only storage: nothing of Dear ImGui's logic runs.
}  // namespace
namespace ImGui {
void* MemAlloc(size_t size) { return std::malloc(size); }
void MemFree(void* ptr) { std::free(ptr); }
}  // namespace ImGui
ImDrawList::ImDrawList(ImDrawListSharedData* shared_data) { _Data = shared_data; }
ImDrawList::~ImDrawList() {}
void ImDrawListSplitter::ClearFreeMemory() {}
void ImTextureData::DestroyPixels() { Pixels = nullptr; }  // the test's pixels belong to a TexturePair
void ImDrawData::Clear() {
  Valid = false;
  CmdListsCount = TotalIdxCount = TotalVtxCount = 0;
  CmdLists.resize(0);
  DisplayPos = DisplaySize = FramebufferScale = ImVec2(0.0f, 0.0f);
  OwnerViewport = nullptr;
  Textures = nullptr;
}
namespace {

// A texture of Dear ImGui on both sides: one ImTextureData for ours and one for NativeXRenderer's, with the same
// requests; each side answers on its own.
struct TexturePair {
  ImTextureData ours, theirs;
  std::vector<uint8_t> pixels;
  bool known = false;  // asked for at least once
};

void set_request(TexturePair& t, ImTextureStatus status) {
  t.ours.Status = t.theirs.Status = status;
}

void fill_texture(TexturePair& t) {
  const bool alpha8 = rnd(2) == 0;
  const int w = 1 + int(rnd(128)), h = 1 + int(rnd(128));
  t.pixels.assign(size_t(w) * h * (alpha8 ? 1 : 4), 0);
  for (uint8_t& b : t.pixels) b = uint8_t(g_rng());
  uint8_t* pixels = rnd(12) ? t.pixels.data() : nullptr;  // no pixels: the upload fails and asks again
  for (ImTextureData* d : {&t.ours, &t.theirs}) {
    d->Format = alpha8 ? ImTextureFormat_Alpha8 : ImTextureFormat_RGBA32;
    d->BytesPerPixel = alpha8 ? 1 : 4;
    d->Width = w;
    d->Height = h;
    d->Pixels = pixels;
  }
}

// The requests of one frame, as Dear ImGui would make them.
void ask_textures(std::vector<TexturePair>& textures) {
  for (TexturePair& t : textures) {
    if (!t.known || t.ours.Status == ImTextureStatus_WantCreate) {
      if (!t.known || rnd(3) == 0) fill_texture(t);
      set_request(t, ImTextureStatus_WantCreate);
      t.known = true;
      continue;
    }
    if (t.ours.Status == ImTextureStatus_Destroyed) {
      if (rnd(2)) {
        fill_texture(t);
        set_request(t, ImTextureStatus_WantCreate);
      }
      continue;
    }
    switch (rnd(6)) {
      case 0:
        fill_texture(t);  // a new size or format: made again whole
        set_request(t, ImTextureStatus_WantUpdates);
        break;
      case 1:
        set_request(t, ImTextureStatus_WantDestroy);
        t.ours.WantDestroyNextFrame = t.theirs.WantDestroyNextFrame = rnd(2) == 0;
        break;
      default:
        break;  // OK: nothing asked
    }
  }
}

// One overlay frame on both sides: the same lists, each side's commands naming its own textures.
struct FramePair {
  ImVector<ImTextureData*> ours_list, theirs_list;
  ImDrawData ours, theirs;
  std::vector<ImDrawList*> lists;
  FramePair() = default;
  FramePair(const FramePair&) = delete;
  FramePair& operator=(const FramePair&) = delete;
  ~FramePair() {
    for (ImDrawList* l : lists) delete l;
  }
};

void make_frame(std::vector<TexturePair>& textures, uint32_t tw, uint32_t th, FramePair& f) {
  for (TexturePair& t : textures) {
    if (rnd(8) == 0) continue;  // not in this frame's list
    f.ours_list.push_back(&t.ours);
    f.theirs_list.push_back(&t.theirs);
  }
  const uint32_t list_count = rnd(10) ? 1 + rnd(3) : 0;
  const bool keep_textures = rnd(10) != 0;
  f.ours.Textures = keep_textures ? &f.ours_list : nullptr;
  f.theirs.Textures = keep_textures ? &f.theirs_list : nullptr;
  const ImVec2 pos = rnd(3) ? ImVec2(0.0f, 0.0f) : ImVec2(rndf(-300.0f, 300.0f), rndf(-300.0f, 300.0f));
  const float dw = rnd(10) == 0 ? (rnd(2) ? 0.0f : -float(tw)) : rnd(3) ? float(tw) : rndf(100.0f, 3000.0f);
  const float dh = rnd(3) ? float(th) : rndf(100.0f, 2000.0f);
  for (ImDrawData* d : {&f.ours, &f.theirs}) {
    d->Valid = true;
    d->DisplayPos = pos;
    d->DisplaySize = ImVec2(dw, dh);
  }
  ImDrawListSharedData* shared = nullptr;
  for (uint32_t l = 0; l < list_count; ++l) {
    ImDrawList* list = new ImDrawList(shared);
    ImDrawList* other = new ImDrawList(shared);
    f.lists.push_back(list);
    f.lists.push_back(other);
    const uint32_t vertex_count = 3 + rnd(300);
    for (uint32_t v = 0; v < vertex_count; ++v) {
      ImDrawVert x;
      x.pos = ImVec2(pos.x + rndf(-0.1f, 1.1f) * dw, pos.y + rndf(-0.1f, 1.1f) * dh);
      x.uv = ImVec2(rndf(-0.2f, 1.2f), rndf(-0.2f, 1.2f));
      x.col = ImU32(g_rng());
      list->VtxBuffer.push_back(x);
    }
    const uint32_t index_count = 3 * (1 + rnd(200));
    const uint32_t vertex_offset_max = rnd(4) ? 0 : vertex_count / 2;
    for (uint32_t i = 0; i < index_count; ++i) list->IdxBuffer.push_back(ImDrawIdx(rnd(vertex_count - vertex_offset_max)));
    const uint32_t command_count = 1 + rnd(12);
    for (uint32_t c = 0; c < command_count; ++c) {
      ImDrawCmd cmd;
      const uint32_t first = 3 * rnd(index_count / 3);
      cmd.IdxOffset = first;
      cmd.ElemCount = rnd(20) ? std::min(3 * (1 + rnd(40)), index_count - first) : 0;
      cmd.VtxOffset = vertex_offset_max ? rnd(vertex_offset_max + 1) : 0;
      if (rnd(25) == 0) cmd.UserCallback = ImDrawCallback_ResetRenderState;  // never called by either side
      const float x1 = pos.x + rndf(-0.2f, 1.0f) * dw;
      const float y1 = pos.y + rndf(-0.2f, 1.0f) * dh;
      cmd.ClipRect = ImVec4(x1, y1, rnd(10) ? x1 + rndf(-0.1f, 1.0f) * dw : NAN, y1 + rndf(-0.1f, 1.0f) * dh);
      list->CmdBuffer.push_back(cmd);
    }
    other->VtxBuffer = list->VtxBuffer;
    other->IdxBuffer = list->IdxBuffer;
    other->CmdBuffer = list->CmdBuffer;
    for (int c = 0; c < list->CmdBuffer.Size; ++c) {
      const int which = rnd(4) ? int(rnd(uint32_t(textures.size()))) : -1;
      list->CmdBuffer[c].TexRef = ImTextureRef();
      other->CmdBuffer[c].TexRef = ImTextureRef();
      if (which >= 0) {
        list->CmdBuffer[c].TexRef._TexData = &textures[size_t(which)].ours;
        other->CmdBuffer[c].TexRef._TexData = &textures[size_t(which)].theirs;
      }
    }
    f.ours.CmdLists.push_back(list);
    f.theirs.CmdLists.push_back(other);
    f.ours.TotalVtxCount += list->VtxBuffer.Size;
    f.ours.TotalIdxCount += list->IdxBuffer.Size;
  }
  f.ours.CmdListsCount = f.theirs.CmdListsCount = f.ours.CmdLists.Size;
  f.theirs.TotalVtxCount = f.ours.TotalVtxCount;
  f.theirs.TotalIdxCount = f.ours.TotalIdxCount;
}

// Both sides answered every request the same way: the same status, an id or none.
void expect_same_answers(const std::vector<TexturePair>& textures, const char* where) {
  char what[200];
  for (size_t i = 0; i < textures.size(); ++i) {
    const TexturePair& t = textures[i];
    std::snprintf(what, sizeof(what), "%s texture %zu: status %d and %d, id %s and %s", where, i, int(t.ours.Status),
                  int(t.theirs.Status), t.ours.TexID ? "set" : "none", t.theirs.TexID ? "set" : "none");
    expect(t.ours.Status == t.theirs.Status && (t.ours.TexID != 0) == (t.theirs.TexID != 0), what);
  }
}

// The overlay's last frame drawn once more gives the picture that it gave the first time, frame after frame and more
// often than there are buffers. It is not drawn over a target of another size, nor when its textures went or the caller
// forgot it.
uint64_t test_draw_again(Gpu& g, Overlay& overlay, std::vector<TexturePair>& textures, Img& image, uint32_t w, uint32_t h,
                         const std::vector<uint8_t>& start, uint32_t round) {
  char what[200];
  const PassTarget target{image.view, image.format, w, h};
  // One frame of the overlay over the first picture; what `record` returned is given back.
  std::vector<uint8_t> picture;
  const auto drawn = [&](auto record) {
    upload(g, image, start, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    VkCommandBuffer cmd = g.pool.begin();
    const bool answer = record(cmd);
    const uint64_t point = g.pool.submit(cmd);
    expect(point && g.device.graphics.wait(point), "the submit of a frame drawn again");
    overlay.close(point);
    image.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    picture = read_back(g, image);
    return answer;
  };
  ask_textures(textures);
  FramePair frame;
  make_frame(textures, w, h, frame);
  const bool held = drawn([&](VkCommandBuffer cmd) {
    const uint64_t before = overlay.stats().rendered;
    render_imgui(overlay, cmd, target, frame.ours);
    return overlay.stats().rendered > before;
  });
  const std::vector<uint8_t> once = picture;
  for (int i = 0; i < 5; ++i) {
    const bool again = drawn([&](VkCommandBuffer cmd) { return overlay.draw_again(cmd, target); });
    std::snprintf(what, sizeof(what), "overlay round %u: the last frame drawn again, time %d", round, i + 1);
    expect(again == held && picture == once, what);
  }
  const PassTarget smaller{image.view, image.format, w - 1, h};
  std::snprintf(what, sizeof(what), "overlay round %u: not over another size", round);
  expect(!drawn([&](VkCommandBuffer cmd) { return overlay.draw_again(cmd, smaller); }) && picture == start, what);
  if (round & 1) {
    release_imgui_textures(overlay);
  } else {
    overlay.forget();
  }
  std::snprintf(what, sizeof(what), "overlay round %u: not after its end", round);
  expect(!drawn([&](VkCommandBuffer cmd) { return overlay.draw_again(cmd, target); }) && picture == start, what);
  return held ? 5 : 0;
}

void test_overlay(Gpu& g, Reference& ref, uint32_t rounds) {
  char what[200];
  uint64_t draws = 0, frames = 0, uploads = 0, destroys = 0, releases = 0, white_draws = 0, again = 0;
  Chain chain;
  std::string error;
  if (!chain.create(g.device, g.allocator, g.pool, ChainConfig(), &error)) {
    expect(false, error.c_str());
    return;
  }
  for (uint32_t r = 0; r < rounds; ++r) {
    Overlay overlay;
    expect(overlay.create(g.device, g.allocator, chain.passes(), &error), "overlay");
    nxr_ref::reset();
    nxr_ref::init_overlay();
    ref.clear_round();
    const uint32_t tw = 16 + rnd(1600), th = 16 + rnd(1000);
    Img ours_target, ref_target;
    make_image(g, ours_target, tw, th, VK_FORMAT_R8G8B8A8_UNORM, false);
    make_image(g, ref_target, tw, th, VK_FORMAT_R8G8B8A8_UNORM, false);
    std::vector<uint8_t> start(size_t(tw) * th * 4);
    for (uint8_t& b : start) b = uint8_t(g_rng());
    upload(g, ours_target, start, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    upload(g, ref_target, start, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    const int target_id = nxr_ref::external_texture(tw, th, nxr_ref::Format::kRgba8);
    ref.bind(target_id, &ref_target);

    std::vector<TexturePair> textures(1 + rnd(4));
    const uint32_t frame_count = 1 + rnd(4);
    for (uint32_t f = 0; f < frame_count; ++f) {
      ask_textures(textures);
      FramePair frame;
      make_frame(textures, tw, th, frame);
      // Ours: the glue's call, inside the UI system's DrawOverlays. NativeXRenderer's: its Present.
      const uint64_t before = overlay.stats().textures;
      VkCommandBuffer cmd = g.pool.begin();
      render_imgui(overlay, cmd, {ours_target.view, ours_target.format, tw, th}, frame.ours);
      const uint64_t point = g.pool.submit(cmd);
      expect(point && g.device.graphics.wait(point), "our overlay submit");
      overlay.close(point);
      uploads += overlay.stats().textures - before;
      nxr_ref::reset();
      nxr_ref::overlay_present(target_id, tw, th, &frame.theirs);
      ref.run(nxr_ref::recording(), 0);
      ++frames;
      for (const ImDrawList* list : frame.ours.CmdLists) {
        for (const ImDrawCmd& c : list->CmdBuffer) white_draws += !c.UserCallback && c.ElemCount && !c.GetTexID();
      }
      std::snprintf(what, sizeof(what), "overlay round %u frame %u", r, f);
      expect_same_answers(textures, what);
      for (const TexturePair& t : textures) destroys += t.ours.Status == ImTextureStatus_Destroyed;
    }
    // Sometimes the overlay goes before another renderer takes the window: every texture asks to be made again.
    if (rnd(4) == 0) {
      release_imgui_textures(overlay);
      nxr_ref::overlay_release();
      ++releases;
      for (size_t i = 0; i < textures.size(); ++i) {
        const TexturePair& t = textures[i];
        std::snprintf(what, sizeof(what), "overlay round %u release texture %zu: status %d and %d", r, i,
                      int(t.ours.Status), int(t.theirs.Status));
        expect(t.ours.Status == t.theirs.Status && t.ours.TexID == 0 && t.theirs.TexID == 0, what);
      }
    }
    ours_target.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    const std::vector<uint8_t> a = read_back(g, ours_target), b = read_back(g, ref_target);
    size_t differ = 0;
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) differ += a[i] != b[i];
    std::snprintf(what, sizeof(what), "overlay round %u: %u frames over %ux%u: %zu bytes differ", r, frame_count, tw, th,
                  differ);
    expect(a.size() == b.size() && differ == 0, what);
    draws += overlay.stats().draws;
    again += test_draw_again(g, overlay, textures, ours_target, tw, th, start, r);
    g.device.graphics.wait_idle();
    overlay.destroy();
    ref.clear_round();
    destroy_image(g, ours_target);
    destroy_image(g, ref_target);
  }
  chain.destroy();
  std::printf("overlay: %u rounds, %llu frames, %llu draws drawn (%llu with white), %llu textures made, %llu "
              "destroyed, %llu releases, %llu frames drawn again\n",
              rounds, (unsigned long long)frames, (unsigned long long)draws, (unsigned long long)white_draws,
              (unsigned long long)uploads, (unsigned long long)destroys, (unsigned long long)releases,
              (unsigned long long)again);
}

// The tests of the presenter run for each way of a picture to the window (PresenterConfig::in_order). In the first the card
// waits for the program's word that an image is there, in the others no submit does. The backend refuses a picture there
// while one would (Device::refuses_open_words). The first is the way before and runs with --before alone: with NVIDIA's driver
// 621.47, on its direct way to the screen, a word that comes late can lock the driver for good, and then the process stays
// until the PC restarts (docs/renderer-backend.md, "Nothing waits for a word").
enum class Way { kCardWaits, kInOrder, kCopyAll };
std::vector<Way> g_ways = {Way::kInOrder, Way::kCopyAll};
Way g_way = Way::kInOrder;
PresenterConfig our_config(Gpu& g) {
  PresenterConfig pc;
  pc.in_order = g_way != Way::kCardWaits;
  pc.copy_all = g_way == Way::kCopyAll;
  pc.allocator = &g.allocator;
  g.device.refuses_open_words = true;  // in the way before too, for that reason
  return pc;
}
const char* way() {
  return g_way == Way::kCardWaits ? "the card waits for the image" : g_way == Way::kInOrder ? "in order" : "in order, all copied";
}
// Before the last pass, as the game does it (bind_render.cpp, show_frame).
void as_the_game(Presenter& presenter) {
  if (g_way == Way::kInOrder && presenter.image_late()) presenter.wait_first(std::chrono::milliseconds(1));
}
bool as_asked(const Presenter::Stats& s) {
  return s.copied <= s.presented && (g_way != Way::kCardWaits || !s.copied) && (g_way != Way::kCopyAll || s.copied == s.presented);
}

// ---------------------------------------------------------------------------------------------------------------
// The pages before the game (src/pregame.h) on the hidden window, against NativeXRenderer 0.4.8.7's pregame.cpp: frames
// with random overlay frames, some while minimized, the last one's picture copied from the swap chain's image and
// compared with NativeXRenderer's record run into an image of the same size; then the stop's ReleaseTextures.

void test_pregame(Gpu& g, Reference& ref, uint32_t rounds) {
  if (!g.windowed) {
    std::printf("pregame: no window system here (skipped)\n");
    return;
  }
  char what[200];
  uint64_t shown = 0, minimized = 0, pictures = 0;
  const uint32_t w = 640, h = 360;
  for (uint32_t r = 0; r < rounds; ++r) {
    PreGame pre;
    std::string error;
    PresenterConfig pc = our_config(g);
    pc.acquire_ahead = rnd(2) == 0;
    expect(pre.create(g.device, g.allocator, g.pool, g.surface, w, h, pc, &error), "pregame");
    nxr_ref::reset();
    ref.clear_round();
    Img ref_target;
    make_image(g, ref_target, w, h, VK_FORMAT_R8G8B8A8_UNORM, false);
    const int target_id = nxr_ref::external_texture(w, h, nxr_ref::Format::kRgba8);
    ref.bind(target_id, &ref_target);
    nxr_ref::pregame_start(target_id, w, h);
    std::vector<TexturePair> textures(1 + rnd(4));
    const uint32_t frame_count = 2 + rnd(4);
    backend::Buffer copy;
    VkFormat format = VK_FORMAT_UNDEFINED;
    for (uint32_t f = 0; f < frame_count; ++f) {
      const bool last = f == frame_count - 1;
      const bool down = !last && rnd(4) == 0;  // minimized: nothing at all on either side
      ask_textures(textures);
      FramePair frame;
      make_frame(textures, w, h, frame);
      if (last) {
        g.allocator.make_buffer(VkDeviceSize(w) * h * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, backend::MemoryUse::kReadback,
                                copy);
      }
      const bool ours_shown = pre.frame(down ? 0 : w, down ? 0 : h,
                                        [&](VkCommandBuffer cmd, const PassTarget& target, Overlay& overlay) {
                                          format = target.format;
                                          render_imgui(overlay, cmd, target, frame.ours);
                                        },
                                        last ? copy.handle : VK_NULL_HANDLE);
      expect(ours_shown == !down, "our pages before the game shown unless minimized");
      shown += ours_shown;
      minimized += down;
      nxr_ref::reset();
      nxr_ref::pregame_frame(down, &frame.theirs);
      ref.run(nxr_ref::recording(), 0);
      std::snprintf(what, sizeof(what), "pregame round %u frame %u", r, f);
      expect_same_answers(textures, what);
    }
    g.device.wait_idle();
    g.allocator.invalidate(copy.memory);
    std::vector<uint8_t> a(copy.data(), copy.data() + copy.size);
    if (format == VK_FORMAT_B8G8R8A8_UNORM) {
      for (size_t i = 0; i + 3 < a.size(); i += 4) std::swap(a[i], a[i + 2]);
    }
    const std::vector<uint8_t> b = read_back(g, ref_target);
    size_t differ = 0;
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) differ += a[i] != b[i];
    std::snprintf(what, sizeof(what), "pregame round %u: the last of %u frames (format %d): %zu bytes differ", r,
                  frame_count, int(format), differ);
    expect(a.size() == b.size() && differ == 0, what);
    ++pictures;
    // StopPreGamePresenter: Dear ImGui's textures made again by the next renderer.
    release_imgui_textures(pre.overlay());
    const uint64_t theirs_frames = nxr_ref::pregame_stop();
    for (size_t i = 0; i < textures.size(); ++i) {
      const TexturePair& t = textures[i];
      std::snprintf(what, sizeof(what), "pregame round %u stop texture %zu: status %d and %d", r, i, int(t.ours.Status),
                    int(t.theirs.Status));
      expect(t.ours.Status == t.theirs.Status && t.ours.TexID == 0 && t.theirs.TexID == 0, what);
    }
    std::snprintf(what, sizeof(what), "pregame round %u: frames presented, ours %llu, theirs %llu", r,
                  (unsigned long long)pre.frames(), (unsigned long long)theirs_frames);
    expect(pre.frames() == theirs_frames, what);
    expect(pre.presenter().stats().failures == 0, "no present of the pages failed");
    expect(as_asked(pre.presenter().stats()), "the pages' way to the window");
    pre.destroy();
    g.allocator.destroy(copy);
    ref.clear_round();
    destroy_image(g, ref_target);
  }
  std::printf("pregame: %u rounds, %llu frames shown, %llu minimized, %llu pictures of the swap chain compared\n",
              rounds, (unsigned long long)shown, (unsigned long long)minimized, (unsigned long long)pictures);
}

// ---------------------------------------------------------------------------------------------------------------
// The presenter on the hidden window.

void test_presenter(Gpu& g, uint32_t frames_each) {
  if (!g.windowed) {
    std::printf("presenter: no window system here (skipped)\n");
    return;
  }
  uint32_t count = 0;
  const auto& fn = g.device.fn;
  fn.vkGetPhysicalDeviceSurfacePresentModesKHR(g.device.physical, g.surface.handle, &count, nullptr);
  std::vector<VkPresentModeKHR> supported(count);
  fn.vkGetPhysicalDeviceSurfacePresentModesKHR(g.device.physical, g.surface.handle, &count, supported.data());
  VkSurfaceCapabilitiesKHR caps{};
  fn.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g.device.physical, g.surface.handle, &caps);
  const bool takes_storage = caps.supportedUsageFlags & VK_IMAGE_USAGE_STORAGE_BIT;
  ChainConfig cc;
  cc.filter = Filter::kFsr;
  Chain chain;
  std::string error;
  expect(chain.create(g.device, g.allocator, g.pool, cc, &error), "presenter's chain");
  GammaRamp ramp;
  random_ramp(ramp);
  chain.set_ramp(ramp);
  Img front;
  make_image(g, front, 320, 180, VK_FORMAT_R8G8B8A8_UNORM, false);
  std::vector<uint8_t> texels(320 * 180 * 4);
  for (uint8_t& b : texels) b = uint8_t(g_rng());
  upload(g, front, texels, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  const FrontBuffer fb{front.view, 320, 180, 6, 0 | 1 << 3 | 2 << 6 | 3 << 9};
  uint64_t presented = 0, pictures = 0, ahead_frames = 0;
  uint32_t turn = 0;
  for (bool ahead : {false, true})
  for (const char* mode : {"", "vsync", "mailbox", "immediate"}) {
    Presenter presenter;
    // NIS writes the window's image itself, FSR 1 draws into it. The filter changes in the middle.
    chain.set_scaling(turn++ % 2 ? Filter::kNis : Filter::kFsr, -1.0f);
    presenter.set_storage(chain.wants_storage());
    PresenterConfig pc = our_config(g);
    pc.present_mode = mode;
    pc.acquire_ahead = ahead;
    expect(presenter.create(g.device, g.surface, 640, 360, pc, &error), "presenter");
    for (int vsync : {-1, 0, 1}) {
      presenter.set_vsync(vsync);
      for (uint32_t f = 0; f < frames_each; ++f) {
        // The first frame after a change of V-Sync still shows with the swap chain made before (ApplyPresentMode after
        // the present). With V-Sync 0 the window's size changes and changes back (an image acquired ahead is shown
        // at the old size first).
        if (vsync == 0 && f == 1) expect(presenter.update_size(800, 450), "a new size");
        if (vsync == 0 && f == 2) expect(presenter.update_size(640, 360), "the size again");
        if (vsync == 0 && f == 1) {
          chain.set_scaling(chain.filter() == Filter::kNis ? Filter::kFsr : Filter::kNis, -1.0f);
          presenter.set_storage(chain.wants_storage());
        }
        VkCommandBuffer cmd = g.pool.begin();
        PassTarget target;
        const bool shown = presenter.begin(cmd, target);
        expect(shown, "an image of the swap chain");
        backend::Buffer copy;
        Img plain;
        const bool check = shown && f == frames_each - 1;
        if (check) {
          expect(!!target.storage == (chain.wants_storage() && takes_storage), "the window's image is given to NIS alone");
        }
        if (shown) {
          chain.compose(cmd, &fb, target);
          if (check) {
            g.allocator.make_buffer(VkDeviceSize(target.width) * target.height * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                    backend::MemoryUse::kReadback, copy);
            make_image(g, plain, target.width, target.height, target.format, false);
            to_layout(g, cmd, plain, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            chain.compose(cmd, &fb, {plain.view, plain.format, plain.width, plain.height});
          }
          presenter.end(cmd, check ? copy.handle : VK_NULL_HANDLE);
        }
        const backend::Queue::Wait wait = presenter.wait();
        const VkSemaphore signal = presenter.signal();
        const uint64_t point = shown ? g.pool.submit(cmd, &wait, 1, &signal, 1) : g.pool.submit(cmd);
        chain.close(point);
        presenter.present(point);
        if (check) {
          g.device.wait_idle();  // with a copy it is the window's own image, read after it
          g.allocator.invalidate(copy.memory);
          const std::vector<uint8_t> a(copy.data(), copy.data() + copy.size);
          const std::vector<uint8_t> b = read_back(g, plain);
          expect(a == b, "the swap chain's image is the chain's picture");
          ++pictures;
          g.allocator.destroy(copy);
          destroy_image(g, plain);
        }
      }
      const std::string wanted = wanted_present_mode(vsync, false, mode);
      const VkPresentModeKHR expected = pick_present_mode(present_modes_for(wanted, false), false, supported);
      char what[160];
      std::snprintf(what, sizeof(what), "present mode for \"%s\" with V-Sync %d: ours %d, wanted %d", mode, vsync,
                    int(presenter.mode()), int(expected));
      expect(presenter.mode() == expected && presenter.applied_mode() == wanted, what);
    }
    presented += presenter.stats().presented;
    ahead_frames += presenter.stats().ahead;
    expect(presenter.stats().failures == 0, "no present failed");
    expect(as_asked(presenter.stats()) && !presenter.stats().not_copied,
           "every picture took the way that was asked for");
    expect(ahead == (presenter.stats().ahead > 0), "images acquired ahead only with acquire_ahead");
    g.device.graphics.wait_idle();
    presenter.destroy();
  }
  g.device.graphics.wait_idle();
  std::printf("presenter, %s: %llu frames presented on a hidden window (%llu into an image acquired ahead), %llu pictures "
              "of the swap chain checked; the window takes storage: %s, NIS wrote it %llu times\n",
              way(),
              (unsigned long long)presented, (unsigned long long)ahead_frames, (unsigned long long)pictures,
              takes_storage ? "yes" : "no", (unsigned long long)chain.stats().stored);
  chain.destroy();
  destroy_image(g, front);
}

// What the copy to the window costs the card (PresenterConfig::in_order), for a quiet PC.
void time_copies(Gpu& g) {
  for (const VkExtent2D size : {VkExtent2D{1280, 800}, VkExtent2D{1920, 1080}, VkExtent2D{2560, 1440}, VkExtent2D{3840, 2160}}) {
    Img from, to;
    if (!make_image(g, from, size.width, size.height, VK_FORMAT_R8G8B8A8_UNORM, false) ||
        !make_image(g, to, size.width, size.height, VK_FORMAT_R8G8B8A8_UNORM, false))
      return;
    constexpr uint32_t kCopies = 200;
    double least = 1e9;
    for (int turn = 0; turn < 5; ++turn) {
      const VkCommandBuffer cmd = g.pool.begin();
      to_layout(g, cmd, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
      for (uint32_t i = 0; i < kCopies; ++i) {
        to_layout(g, cmd, to, VK_IMAGE_LAYOUT_GENERAL);
        to_layout(g, cmd, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkImageCopy copy{};
        copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.extent = {size.width, size.height, 1};
        g.device.fn.vkCmdCopyImage(cmd, from.image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to.image.handle,
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
      }
      const auto begun = std::chrono::steady_clock::now();
      g.device.graphics.wait(g.pool.submit(cmd));
      least = std::min(least, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count());
    }
    std::printf("   a copy of %u x %u: %.3f ms of the card, %.1f MB a picture\n", size.width, size.height, least / kCopies,
                double(from.image.memory.size) / 1048576.0);
    destroy_image(g, from);
    destroy_image(g, to);
  }
}

// ---------------------------------------------------------------------------------------------------------------
// When a picture goes to the driver (ShowWhen).

// LostImages and present_mode_instead: when another present mode is taken, and which.
void test_lost_rules() {
  LostImages lost;
  expect(!lost.note(10.0) && !lost.note(40.0) && !lost.note(71.0), "three images lost in more than a minute");
  expect(lost.note(99.0), "three within a minute");
  expect(!lost.note(99.5) && !lost.note(100.0) && lost.note(100.5), "and it counts from nothing after that");
  constexpr VkPresentModeKHR kFifo = VK_PRESENT_MODE_FIFO_KHR, kMail = VK_PRESENT_MODE_MAILBOX_KHR,
                             kNow = VK_PRESENT_MODE_IMMEDIATE_KHR;
  const std::vector<VkPresentModeKHR> all = {kNow, kMail, kFifo};
  expect(present_mode_instead(kNow, all, {}) == kNow, "nothing avoided");
  expect(present_mode_instead(kNow, all, {kFifo}) == kNow, "another one avoided");
  expect(present_mode_instead(kNow, all, {kNow}) == kMail && present_mode_instead(kFifo, all, {kFifo}) == kMail &&
             present_mode_instead(kMail, all, {kMail}) == kNow, "the best of the others");
  expect(present_mode_instead(kNow, {kNow, kFifo}, {kNow}) == kFifo, "V-Sync where there is no other");
  expect(present_mode_instead(kNow, {kNow, kFifo}, {kNow}, false) == kNow && present_mode_instead(kFifo, all, {}, false) == kFifo,
         "but not where it can stand");
  expect(present_mode_instead(kNow, all, {kNow, kMail}) == kFifo && present_mode_instead(kNow, all, all) == kNow,
         "the last one left, and the wanted one when none is");
}

void test_show_when() {
  for (bool behind : {false, true}) {
    expect(!early_submit(ShowWhen::kAtOnce, behind) && !early_submit(ShowWhen::kDone, behind), "one submit a frame");
    expect(early_submit(ShowWhen::kNearlyDone, behind), "two submits a frame");
    expect(early_submit(ShowWhen::kWhenBehind, behind) == behind, "two submits a frame behind the card");
  }
}

// ---------------------------------------------------------------------------------------------------------------
// The card's time of a frame (CardTimer): what it worked, without the pauses between the frame's submits and without what a
// submit waits for. The waits here are a hundred times as long as the work, so that a busy card does not matter.

void test_card_timer(Gpu& g) {
  backend::Functions& fn = g.device.fn;
  if (!g.device.features.timestamps || !g.device.graphics.timestamp_bits) return;
  constexpr std::chrono::milliseconds kLong{250};
  constexpr double kShort = 200.0;
  backend::Buffer room;
  expect(g.allocator.make_buffer(16 << 20, VK_BUFFER_USAGE_TRANSFER_DST_BIT, backend::MemoryUse::kDevice, room), "a buffer");
  VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
  type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
  VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
  info.pNext = &type;
  VkSemaphore gate = VK_NULL_HANDLE;
  expect(fn.vkCreateSemaphore(g.device.handle, &info, nullptr, &gate) == VK_SUCCESS, "a semaphore");
  uint64_t opened = 0;
  const auto open = [&] {
    VkSemaphoreSignalInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
    signal.semaphore = gate;
    signal.value = ++opened;
    expect(fn.vkSignalSemaphore(g.device.handle, &signal) == VK_SUCCESS, "the semaphore is signaled");
  };
  const PFN_vkResetQueryPool host_reset = fn.vkResetQueryPool;
  uint64_t frames = 0;
  double slowest = 0;
  for (const bool on_host : {true, false}) {
    if (on_host && !host_reset) continue;
    fn.vkResetQueryPool = on_host ? host_reset : nullptr;
    CardTimer timer;
    expect(timer.create(g.device), "the clock");
    const auto work = [&](VkCommandBuffer cmd) {
      for (int i = 0; i < 4; ++i) {
        fn.vkCmdFillBuffer(cmd, room.handle, 0, VK_WHOLE_SIZE, uint32_t(i));
        VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        b.srcAccessMask = b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &b, 0, nullptr, 0,
                                nullptr);
      }
    };
    // A submit as the session makes it: some have a second command buffer in front.
    const auto submit = [&](bool in_front, bool waits, bool told = true) {
      const VkCommandBuffer cmd = g.pool.begin();
      timer.begin(cmd);
      VkCommandBuffer front = VK_NULL_HANDLE;
      if (in_front) {
        front = g.pool.begin();
        timer.begin(front);
        work(front);
        timer.end(front);
      }
      work(cmd);
      timer.end(cmd);
      backend::Queue::Wait wait;
      wait.semaphore = gate;
      wait.value = opened + 1;
      wait.stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;  // as the presenter's, for the window's picture
      const uint64_t point = g.pool.submit(cmd, &wait, waits ? 1 : 0, nullptr, 0, front);
      expect(point != 0, "a submit");
      if (told) timer.submitted(point);
      return point;
    };
    uint64_t number = 0, last = 0, got = 0;
    double ms = 0;
    const auto taken = [&](uint64_t want, const char* what) {
      g.device.graphics.wait(last);
      const bool there = timer.take(got, ms);
      expect(there && got == want && ms > 0.0, what);
      in_time(ms < kShort, what);
      if (there) slowest = std::max(slowest, ms), ++frames;
    };
    expect(!timer.take(got, ms), "no frame yet");
    // One submit, two with a pause between them, and one that waits.
    submit(false, false), last = submit(true, false);
    timer.frame(++number);
    taken(number, "a frame");
    submit(false, false);
    std::this_thread::sleep_for(kLong);
    last = submit(true, false);
    timer.frame(++number);
    taken(number, "the pause between two submits is not the card's work");
    submit(true, false);
    last = submit(false, true);
    timer.frame(++number);
    expect(!timer.take(got, ms), "a frame that the card is not through with");
    std::this_thread::sleep_for(kLong);
    open();
    taken(number, "what a submit waits for is not the card's work");
    // A pause between two frames. A submit that the driver refused, as its answer never comes: only that frame is left out.
    std::this_thread::sleep_for(kLong);
    last = submit(false, false);
    timer.frame(++number);
    taken(number, "a pause between two frames");
    submit(false, false, false), last = submit(false, false);
    timer.frame(++number);
    last = submit(false, false);
    timer.frame(++number);
    taken(number, "the frame behind one with a refused submit");
    // A frame without a submit, one with more than there is room for, and the one behind them.
    timer.frame(++number);
    for (int i = 0; i < 1100; ++i) last = submit(false, false);
    timer.frame(++number);
    last = submit(true, false);
    timer.frame(++number);
    g.device.graphics.wait(last);
    timer.take(got, ms);
    expect(!timer.take(got, ms), "a frame with too many submits is left out");
    // Round and round in the ring, two frames behind.
    std::deque<uint64_t> waiting;
    bool in_order = true;
    uint32_t taken_here = 0, longer = 0;  // than any frame of these takes on a card that nobody else fills
    for (uint32_t f = 0; f < 400; ++f) {
      for (uint32_t i = 0, n = 1 + rnd(9); i < n; ++i) last = submit(rnd(3) == 0, false);
      timer.frame(++number);
      waiting.push_back(number);
      if (f % 3 == 2) g.device.graphics.wait(last);
      while (timer.take(got, ms)) {
        in_order = in_order && !waiting.empty() && got == waiting.front() && ms > 0.0;
        ++taken_here, longer += ms >= kShort;
        if (!waiting.empty()) waiting.pop_front();
        ++frames;
      }
    }
    expect(in_order && waiting.size() <= 2, "each frame once and in order");
    in_time(longer * 20 <= taken_here, "nearly every frame is as short as its work");
    g.device.graphics.wait(last);
    timer.destroy();
    expect(!timer.take(got, ms), "no clock, no frame");
  }
  fn.vkResetQueryPool = host_reset;
  fn.vkDestroySemaphore(g.device.handle, gate, nullptr);
  g.allocator.destroy(room);
  std::printf("the card's clock: %llu frames, the longest of those beside a pause of %d ms had %.2f ms\n",
              (unsigned long long)frames, int(kLong.count()), slowest);
}

// ---------------------------------------------------------------------------------------------------------------
// How far back the present looks (frames_in_flight, D630). A frame of ours is held on the GPU, so the answer does not
// hang on how fast the GPU is: whoever waits for it comes back only after it was let go.

void test_frames_in_flight(Gpu& g) {
  // The original's rule (Device::WaitForFramesInFlight): its count is of the frames presented, and it notes the next.
  for (uint32_t r = 0; r < 4000; ++r) {
    const uint64_t read = rnd(5) ? 1 + rnd(4000) : 0, frame = read + rnd(300), depth = rnd(4);
    const uint64_t theirs = read && depth && depth < 2 && read + 120 >= frame ? depth : 2;
    expect(frames_in_flight(frame, read, depth) == theirs, "frames in flight");
  }
  if (!g.windowed) return;
  const auto& fn = g.device.fn;
  // The gate counts up, and the held frame waits for its next number. (An event cannot do it: Vulkan lets nobody set one
  // that a frame on the card waits for, VUID-vkSetEvent-event-09543.)
  VkSemaphoreTypeCreateInfo counts{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
  counts.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
  const VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &counts};
  VkSemaphore gate = VK_NULL_HANDLE;
  expect(fn.vkCreateSemaphore(g.device.handle, &info, nullptr, &gate) == VK_SUCCESS, "a gate");
  if (!gate) return;
  uint64_t opened = 0;
  uint32_t waited = 0, went_on = 0;
  for (uint64_t depth : {0, 1, 2}) {
    for (uint32_t since : {0u, 1u, 119u, 120u, 121u, 1000u}) {  // frames from the read to the last; 1000: no read
      Presenter presenter;
      std::string error;
      expect(presenter.create(g.device, g.surface, 640, 360, our_config(g), &error), "presenter");
      const bool waits = depth == 1 && since <= 120;
      const uint32_t frames = (since < 1000 ? since : 0) + 4;
      std::atomic<bool> gone{false};
      std::mutex lock;
      std::condition_variable back;
      bool returned = false;
      std::thread opener;
      uint64_t last = 0;
      for (uint32_t f = 1; f <= frames; ++f) {
        if (f + since == frames) presenter.note_read_back(depth);
        VkCommandBuffer cmd = g.pool.begin();
        const backend::Queue::Wait held{gate, opened + 1};
        last = f + 1 == frames ? g.pool.submit(cmd, &held, 1) : g.pool.submit(cmd);
        if (f == frames) {
          // The one that must be waited for goes soon. The other only when the present is back, or late if it never is.
          opener = std::thread([&] {
            std::unique_lock<std::mutex> own(lock);
            back.wait_for(own, std::chrono::milliseconds(waits ? 30 : 3000), [&] { return returned; });
            gone.store(true);
            VkSemaphoreSignalInfo open{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
            open.semaphore = gate, open.value = ++opened;
            fn.vkSignalSemaphore(g.device.handle, &open);
          });
        }
        presenter.hidden(last);
      }
      expect(gone.load() == waits, waits ? "the present waits for the frame one back" : "the present looks two back");
      waits ? ++waited : ++went_on;
      {
        std::lock_guard<std::mutex> own(lock);
        returned = true;
      }
      back.notify_one();
      opener.join();
      g.device.graphics.wait(last);
      const uint64_t closer = depth == 1 && since < 1000 ? std::min<uint64_t>(since, 120) + 1 : 0;
      expect(presenter.stats().closer == closer, "the frames that were held closer are counted");
      presenter.destroy();
    }
  }
  fn.vkDestroySemaphore(g.device.handle, gate, nullptr);
  std::printf("frames in flight: %u times the present waited for the frame one back, %u times it did not\n", waited,
              went_on);
}

// ---------------------------------------------------------------------------------------------------------------
// A driver that refuses a call for a while, as it does when the monitor goes, on another session, or with another
// program's layer in between. The picture must be back once it takes the calls again.

struct Refusals {
  PFN_vkAcquireNextImageKHR acquire = nullptr;
  PFN_vkQueuePresentKHR present = nullptr;
  PFN_vkCreateSwapchainKHR swapchain = nullptr;
  PFN_vkGetPhysicalDeviceSurfaceFormatsKHR formats = nullptr;
  PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR capabilities = nullptr;
  // So many calls are still refused.
  std::atomic<int> acquires{0}, presents{0}, swapchains{0}, no_formats{0}, no_capabilities{0}, surfaces{0};
  std::atomic<int> surfaces_made{0}, swapchains_asked{0};
  std::atomic<bool> only_vsync{false}, minimized{false};
  std::atomic<VkSurfaceKHR> lost{VK_NULL_HANDLE};  // nothing works on this one any more
} g_refuse;

bool refused(std::atomic<int>& left) {
  int now = left.load();
  while (now > 0 && !left.compare_exchange_weak(now, now - 1)) {
  }
  return now > 0;
}
VKAPI_ATTR VkResult VKAPI_CALL played_acquire(VkDevice d, VkSwapchainKHR c, uint64_t t, VkSemaphore s, VkFence f,
                                              uint32_t* i) {
  if (refused(g_refuse.acquires) || g_refuse.lost.load()) return VK_ERROR_SURFACE_LOST_KHR;
  return g_refuse.acquire(d, c, t, s, f, i);
}
VKAPI_ATTR VkResult VKAPI_CALL played_present(VkQueue q, const VkPresentInfoKHR* info) {
  return refused(g_refuse.presents) || g_refuse.lost.load() ? VK_ERROR_SURFACE_LOST_KHR : g_refuse.present(q, info);
}
VKAPI_ATTR VkResult VKAPI_CALL played_swapchain(VkDevice d, const VkSwapchainCreateInfoKHR* info,
                                                const VkAllocationCallbacks* a, VkSwapchainKHR* out) {
  ++g_refuse.swapchains_asked;
  if (g_refuse.lost.load() == info->surface) return VK_ERROR_SURFACE_LOST_KHR;
  if (refused(g_refuse.swapchains)) return VK_ERROR_INITIALIZATION_FAILED;
  if (g_refuse.only_vsync.load() && info->presentMode != VK_PRESENT_MODE_FIFO_KHR) return VK_ERROR_INITIALIZATION_FAILED;
  return g_refuse.swapchain(d, info, a, out);
}
VKAPI_ATTR VkResult VKAPI_CALL played_formats(VkPhysicalDevice d, VkSurfaceKHR s, uint32_t* count,
                                              VkSurfaceFormatKHR* out) {
  if (!out && refused(g_refuse.no_formats)) {
    *count = 0;
    return VK_ERROR_SURFACE_LOST_KHR;
  }
  return g_refuse.formats(d, s, count, out);
}
VKAPI_ATTR VkResult VKAPI_CALL played_capabilities(VkPhysicalDevice d, VkSurfaceKHR s, VkSurfaceCapabilitiesKHR* out) {
  if (g_refuse.lost.load() == s || refused(g_refuse.no_capabilities)) return VK_ERROR_SURFACE_LOST_KHR;
  const VkResult r = g_refuse.capabilities(d, s, out);
  if (g_refuse.minimized.load()) out->currentExtent = {0, 0};
  return r;
}
#if defined(_WIN32)
PFN_vkCreateWin32SurfaceKHR g_make_surface = nullptr;
VKAPI_ATTR VkResult VKAPI_CALL played_surface(VkInstance i, const VkWin32SurfaceCreateInfoKHR* info,
                                              const VkAllocationCallbacks* a, VkSurfaceKHR* out) {
  if (refused(g_refuse.surfaces)) return VK_ERROR_INITIALIZATION_FAILED;
  ++g_refuse.surfaces_made;
  g_refuse.lost.store(VK_NULL_HANDLE);
  return g_make_surface(i, info, a, out);
}
#endif

void test_refusals(Gpu& g) {
#if defined(_WIN32)
  if (!g.windowed) return;
  using Clock = std::chrono::steady_clock;
  backend::Functions& fn = g.device.fn;
  g_refuse.acquire = fn.vkAcquireNextImageKHR;
  g_refuse.present = fn.vkQueuePresentKHR;
  g_refuse.swapchain = fn.vkCreateSwapchainKHR;
  g_refuse.formats = fn.vkGetPhysicalDeviceSurfaceFormatsKHR;
  g_refuse.capabilities = fn.vkGetPhysicalDeviceSurfaceCapabilitiesKHR;
  g_make_surface = g.instance.fn.vkCreateWin32SurfaceKHR;
  fn.vkAcquireNextImageKHR = played_acquire;
  fn.vkQueuePresentKHR = played_present;
  fn.vkCreateSwapchainKHR = played_swapchain;
  fn.vkGetPhysicalDeviceSurfaceFormatsKHR = played_formats;
  fn.vkGetPhysicalDeviceSurfaceCapabilitiesKHR = played_capabilities;
  g.instance.fn.vkCreateWin32SurfaceKHR = played_surface;

  // What is checked is the frames missed and the tries, not the time: other programs of this PC change that.
  char what[200];
  uint32_t cases = 0;
  // One frame as the program makes it, 4 ms long. True when it was shown.
  auto frame = [&](Presenter& presenter, bool own_thread) {
    const uint64_t before = presenter.stats().presented, tries = presenter.stats().rescues;
    VkCommandBuffer cmd = g.pool.begin();
    PassTarget target;
    const bool shown = presenter.begin(cmd, target);
    expect(presenter.stats().rescues - tries <= 1, "a frame waits for one try at most");
    if (shown) presenter.end(cmd, VK_NULL_HANDLE);
    const backend::Queue::Wait wait = presenter.wait();
    const VkSemaphore signal = presenter.signal();
    const uint64_t point = shown ? g.pool.submit(cmd, &wait, 1, &signal, 1) : g.pool.submit(cmd);
    if (!shown) {
      presenter.hidden(point);
    } else if (own_thread) {
      presenter.submitted(point);
      std::thread([&] { presenter.show(); }).join();
    } else {
      presenter.present(point);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(4));
    return presenter.stats().presented > before;
  };
  struct Case {
    const char* name;
    std::function<void()> refuse;
    uint64_t tries;    // so many until the picture is back
    int most_missed;   // frames not shown, -1: as many as the pauses between the tries are long
    bool new_size;     // the driver is asked at a new size, with a swap chain that works
  };
  const Case kCases[] = {
      {"one acquire refused", [] { g_refuse.acquires = 1; }, 1, 1, false},
      {"one present refused", [] { g_refuse.presents = 1; }, 1, 1, false},
      {"three presents refused", [] { g_refuse.presents = 3; }, 3, -1, false},
      {"the surface lost for good", [&] { g_refuse.lost = g.surface.handle; }, 1, 1, false},
      {"the surface lost, and no new one for a while",
       [&] { g_refuse.lost = g.surface.handle, g_refuse.surfaces = 4; }, 5, -1, false},
      {"a swap chain refused at a new size", [] { g_refuse.swapchains = 1; }, 1, 1, true},
      {"five swap chains refused at a new size", [] { g_refuse.swapchains = 5; }, 3, -1, true},
      {"no formats at a new size", [] { g_refuse.no_formats = 1; }, 1, 1, true},
      {"no answer about the window at a new size", [] { g_refuse.no_capabilities = 3; }, 2, -1, true},
  };
  uint32_t width = 640;
  for (const bool ahead : {false, true}) {
    for (const bool own_thread : {false, true}) {
      Presenter presenter;
      PresenterConfig pc = our_config(g);
      pc.acquire_ahead = ahead;
      std::string error;
      expect(presenter.create(g.device, g.surface, 640, 360, pc, &error), "presenter");
      const VkPresentModeKHR mode = presenter.mode();
      for (const Case& c : kCases) {
        for (int i = 0; i < 3; ++i) expect(frame(presenter, own_thread), "a picture before the refusal");
        const int surfaces = g_refuse.surfaces_made.load();
        const uint64_t tries = presenter.stats().rescues;
        c.refuse();
        if (c.new_size) expect(presenter.update_size(width = width == 640 ? 800 : 640, 360), "a new size");
        const auto begun = Clock::now();
        const auto ms = [&] { return std::chrono::duration<double, std::milli>(Clock::now() - begun).count(); };
        int missed = 0;
        while (presenter.stats().rescues - tries < c.tries && ms() < 20000.0) missed += !frame(presenter, own_thread);
        const double back = ms();
        std::snprintf(what, sizeof(what), "%s (ahead %d, own thread %d): %llu tries, %d frames missed", c.name, ahead,
                      own_thread, (unsigned long long)(presenter.stats().rescues - tries), missed);
        std::printf("   %s, %.0f ms\n", what, back);
        expect(presenter.stats().rescues - tries == c.tries && (c.most_missed < 0 || missed <= c.most_missed), what);
        for (int i = 0; i < 5; ++i) expect(frame(presenter, own_thread), "every picture after it");
        expect(presenter.stats().rescues - tries == c.tries, "no try after the picture was back");
        expect(g_refuse.surfaces_made.load() > surfaces, "a new surface of the window");
        expect(presenter.mode() == mode, "the same present mode as before");
        ++cases;
      }
      presenter.destroy();
    }
  }
  // The window is minimized while its surface is lost, before or after it: the new surface has no size, so nothing is
  // refused and nothing is tried again. The picture comes back with the window.
  for (const bool ahead : {false, true}) {
    for (const bool minimized_first : {false, true}) {
      Presenter presenter;
      PresenterConfig pc = our_config(g);
      pc.acquire_ahead = ahead;
      std::string error;
      expect(presenter.create(g.device, g.surface, 640, 360, pc, &error), "presenter");
      for (int i = 0; i < 3; ++i) expect(frame(presenter, true), "a picture before the window is minimized");
      if (minimized_first) {
        g_refuse.minimized = true;
        expect(presenter.update_size(width = width == 640 ? 800 : 640, 360), "a new size");
        for (int i = 0; i < 10; ++i) frame(presenter, true);
        g_refuse.lost = g.surface.handle;
      } else {
        g_refuse.lost = g.surface.handle;
        g_refuse.minimized = true;
      }
      for (int i = 0; i < 40; ++i) frame(presenter, true);
      const uint64_t presented = presenter.stats().presented;
      for (int i = 0; i < 20; ++i) expect(!frame(presenter, true), "no picture on a window without a size");
      expect(presenter.stats().rescues == 1 && presenter.stats().presented == presented, "one try, and then quiet");
      g_refuse.minimized = false;
      for (int i = 0; i < 5; ++i) expect(frame(presenter, true), "the picture is back with the window");
      std::printf("   lost and minimized (ahead %d, minimized first %d): %llu tries\n", ahead, minimized_first,
                  (unsigned long long)presenter.stats().rescues);
      presenter.destroy();
      ++cases;
    }
  }
  // Layers of other programs that take V-Sync's mode alone (NativeXRenderer's issue 26).
  g_refuse.only_vsync = true;
  {
    Presenter presenter;
    PresenterConfig pc = our_config(g);
    pc.present_mode = "immediate";
    std::string error;
    expect(presenter.create(g.device, g.surface, 640, 360, pc, &error), "a presenter where only V-Sync works");
    expect(presenter.mode() == VK_PRESENT_MODE_FIFO_KHR, "it shows with V-Sync");
    const int asked = g_refuse.swapchains_asked.load();
    for (int i = 0; i < 5; ++i) expect(frame(presenter, false), "a picture with V-Sync");
    expect(g_refuse.swapchains_asked.load() == asked, "the refused mode is not asked for with every frame");
    // The player's V-Sync in the menu asks again.
    presenter.set_vsync(0);
    for (int i = 0; i < 5; ++i) frame(presenter, false);
    expect(presenter.mode() == VK_PRESENT_MODE_FIFO_KHR && frame(presenter, false), "still with V-Sync");
    g_refuse.only_vsync = false;
    presenter.set_vsync(1);
    for (int i = 0; i < 3; ++i) frame(presenter, false);
    presenter.set_vsync(0);
    for (int i = 0; i < 3; ++i) frame(presenter, false);
    expect(presenter.mode() != VK_PRESENT_MODE_FIFO_KHR && frame(presenter, false), "the mode the driver takes again");
    presenter.destroy();
    ++cases;
  }
  // The start: refused twice, then taken; and never taken.
  {
    Presenter presenter;
    std::string error;
    g_refuse.swapchains = 3;
    expect(presenter.create(g.device, g.surface, 640, 360, our_config(g), &error), "a start with refusals");
    for (int i = 0; i < 3; ++i) expect(frame(presenter, false), "a picture after a start with refusals");
    presenter.destroy();
    g_refuse.swapchains = 1000;
    error.clear();
    expect(!presenter.create(g.device, g.surface, 640, 360, our_config(g), &error), "a start that is always refused");
    std::printf("   a start that is always refused says after %d swap chains: %s\n", 1000 - g_refuse.swapchains.load(),
                error.c_str());
    expect(1000 - g_refuse.swapchains.load() <= 8 && !error.empty(), "it says so");
    g_refuse.swapchains = 0;
    expect(presenter.create(g.device, g.surface, 640, 360, our_config(g), &error), "a start after it");
    expect(frame(presenter, false), "a picture of that start");
    presenter.destroy();
    cases += 3;
  }
  fn.vkAcquireNextImageKHR = g_refuse.acquire;
  fn.vkQueuePresentKHR = g_refuse.present;
  fn.vkCreateSwapchainKHR = g_refuse.swapchain;
  fn.vkGetPhysicalDeviceSurfaceFormatsKHR = g_refuse.formats;
  fn.vkGetPhysicalDeviceSurfaceCapabilitiesKHR = g_refuse.capabilities;
  g.instance.fn.vkCreateWin32SurfaceKHR = g_make_surface;
  std::printf("refusals, %s: %u cases\n", way(), cases);
#else
  (void)g;
#endif
}

// ---------------------------------------------------------------------------------------------------------------
// A screen that holds every image for a while, and a driver that works all the time that it waits for one, as NVIDIA's
// does. The program's own wait takes the same picture and leaves the processor to others.

std::atomic<std::chrono::steady_clock::time_point> g_image_free{std::chrono::steady_clock::time_point{}};
std::atomic<int> g_images_asked{0};

VKAPI_ATTR VkResult VKAPI_CALL late_acquire(VkDevice d, VkSwapchainKHR c, uint64_t t, VkSemaphore s, VkFence f,
                                            uint32_t* i) {
  ++g_images_asked;
  if (std::chrono::steady_clock::now() < g_image_free.load() && t == 0) return VK_NOT_READY;
  while (std::chrono::steady_clock::now() < g_image_free.load()) {
  }
  return g_refuse.acquire(d, c, t, s, f, i);
}

void test_wait_for_image(Gpu& g) {
#if defined(_WIN32)
  if (!g.windowed) return;
  using Clock = std::chrono::steady_clock;
  backend::Functions& fn = g.device.fn;
  g_refuse.acquire = fn.vkAcquireNextImageKHR;
  fn.vkAcquireNextImageKHR = late_acquire;
  constexpr int kFrames = 25;
  constexpr std::chrono::milliseconds kHeld{8};
  uint64_t work[2] = {};  // the processor's clock cycles of this thread
  for (const bool asleep : {false, true}) {
    Presenter presenter;
    PresenterConfig pc = our_config(g);
    pc.sleep_for_image = asleep;
    pc.acquire_ahead = false;
    std::string error;
    expect(presenter.create(g.device, g.surface, 640, 360, pc, &error), "presenter");
    const int asked = g_images_asked;
    double late = 0.0;
    ULONG64 begin = 0, end = 0;
    QueryThreadCycleTime(GetCurrentThread(), &begin);
    for (int i = 0; i < kFrames; ++i) {
      VkCommandBuffer cmd = g.pool.begin();
      PassTarget target;
      g_image_free = Clock::now() + kHeld;
      expect(presenter.begin(cmd, target), "an image, once the screen has one free");
      expect(Clock::now() >= g_image_free.load(), "and not before");
      late += std::chrono::duration<double, std::milli>(Clock::now() - g_image_free.load()).count();
      presenter.end(cmd, VK_NULL_HANDLE);
      const backend::Queue::Wait wait = presenter.wait();
      const VkSemaphore signal = presenter.signal();
      presenter.present(g.pool.submit(cmd, &wait, 1, &signal, 1));
    }
    QueryThreadCycleTime(GetCurrentThread(), &end);
    work[asleep] = end - begin;
    std::printf("   the wait for an image %s: %.1f million cycles in %d frames, %d calls, %.2f ms after it was free\n",
                asleep ? "asleep" : "in the driver", double(work[asleep]) / 1e6, kFrames, g_images_asked - asked,
                late / kFrames);
    expect(presenter.stats().presented == kFrames && presenter.stats().rescues == 0, "every picture is shown");
    presenter.destroy();
  }
  // The longest wait that a caller allows is kept.
  {
    backend::Swapchain chain;
    std::string error;
    expect(chain.create(g.device, g.surface, backend::SwapchainConfig(), 640, 360, &error), "a swap chain");
    backend::Swapchain::Frame frame;
    g_image_free = Clock::now() + std::chrono::seconds(20);
    const auto begun = Clock::now();
    expect(chain.acquire(frame, 5'000'000) == backend::Swapchain::Status::kTimeout, "no image within 5 ms");
    const auto took = Clock::now() - begun;
    expect(took >= std::chrono::milliseconds(5) && took < std::chrono::seconds(10), "and no longer wait");
    g_image_free = Clock::time_point{};
    chain.destroy();
  }
  fn.vkAcquireNextImageKHR = g_refuse.acquire;
  expect(work[1] < work[0] / 3, "asleep, a third of the work at most");
#else
  (void)g;
#endif
}

// ---------------------------------------------------------------------------------------------------------------
// An image that the window never gives, though the driver named it (seen once in a match: docs/r2d/platform.md, "A stop
// for good"). The frames go on, whether the driver tells the card of its images or the program (image_fence). `words`:
// another card, whose images are lost and late (backend/pretend.h).

// The program's way to show: a thread of its own (port/app/src/bind_render_show.cpp).
class Shower {
 public:
  explicit Shower(Presenter& presenter) : thread_([this, &presenter] {
    for (uint32_t done = 0;;) {
      asked_.wait(done);
      while (done != asked_.load()) {
        ++done;
        presenter.show();
      }
      if (stop_.load()) return;
    }
  }) {}
  ~Shower() {
    stop_.store(true);
    ++asked_;
    asked_.notify_one();
    thread_.join();
  }
  void show() {
    ++asked_;
    asked_.notify_one();
  }

 private:
  std::atomic<uint32_t> asked_{0};
  std::atomic<bool> stop_{false};
  std::thread thread_;
};

std::atomic<bool> g_no_more_images{false};
PFN_vkAcquireNextImageKHR g_given_acquire = nullptr;
std::atomic<uint64_t> g_gave_no_image{0}, g_new_chains{0}, g_signals_lost{0}, g_went_on{0}, g_stood{0},
    g_words{0};  // such lines in the log. g_words: something waits for a word that this program still has to give
void count_lines(int level, const char* text) {
  g_gave_no_image += std::strstr(text, "the window gave no image") == text;
  g_new_chains += std::strstr(text, "swap chain ") == text;
  g_signals_lost += std::strstr(text, "another card: the signal ") == text;
  g_stood += std::strstr(text, "the card stood") == text;
  g_words += std::strstr(text, "which this program still has to give") != nullptr;
  g_went_on += std::strstr(text, "after the window's images were told once more") != nullptr;
  static const auto first = std::chrono::steady_clock::now();
  std::printf("[backend %s, %.3f s] %s\n", level <= 0 ? "info" : level == 1 ? "warning" : "error",
              std::chrono::duration<double>(std::chrono::steady_clock::now() - first).count(), text);
}
VKAPI_ATTR VkResult VKAPI_CALL no_acquire(VkDevice d, VkSwapchainKHR c, uint64_t t, VkSemaphore s, VkFence f, uint32_t* i) {
  return g_no_more_images.load() ? VK_NOT_READY : g_given_acquire(d, c, t, s, f, i);
}

// The calls of the thread that shows, and whether a swap chain is destroyed meanwhile, or while an image of it is held.
std::thread::id g_drawing;
Presenter* g_watched = nullptr;
std::atomic<uint32_t> g_calls_with_it{0};
std::atomic<uint64_t> g_destroyed_under{0};
PFN_vkDestroySwapchainKHR g_given_destroy = nullptr;
PFN_vkQueuePresentKHR g_given_present = nullptr;
PFN_vkWaitForFences g_given_wait = nullptr;
VKAPI_ATTR void VKAPI_CALL watched_destroy(VkDevice d, VkSwapchainKHR c, const VkAllocationCallbacks* a) {
  if (std::this_thread::get_id() == g_drawing && g_watched && (g_calls_with_it.load() || g_watched->held())) ++g_destroyed_under;
  g_given_destroy(d, c, a);
}
VKAPI_ATTR VkResult VKAPI_CALL watched_present(VkQueue q, const VkPresentInfoKHR* info) {
  ++g_calls_with_it;
  const VkResult r = g_given_present(q, info);
  --g_calls_with_it;
  return r;
}
VKAPI_ATTR VkResult VKAPI_CALL watched_wait(VkDevice d, uint32_t n, const VkFence* f, VkBool32 all, uint64_t ns) {
  const bool shows = std::this_thread::get_id() != g_drawing;
  g_calls_with_it += shows;
  const VkResult r = g_given_wait(d, n, f, all, ns);
  g_calls_with_it -= shows;
  return r;
}

// `late_alone`: images that come late and none that never comes. For Khronos' layer, which has a word for each picture
// that is drawn into an image that was given up.
void test_lost_images(const char* words, bool late_alone, bool unseen_alone, double away_s) {
#if defined(_WIN32)
  using Clock = std::chrono::steady_clock;
  // As the game runs (bind_render.cpp, raise_program). NVIDIA's driver needs threads of its own to end a swap chain: at the
  // priority of everybody else, on processors that others fill, that took 0.6 to 2.5 s, and so at most 37 ms.
  SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
  Gpu g;
  std::string error;
  if (!g.create(error, words)) {
    std::printf("FAIL the card of the lost images (%s): %s\n", words, error.c_str());
    ++g_failures;
    return;
  }
  if (!g.windowed) return g.destroy();
  backend::set_log(count_lines);
  if (!g.device.graphics.timeline) {
    std::printf("lost images (%s): no timeline semaphores, so the driver tells the card\n", words);
    return g.destroy();
  }
  backend::Functions& fn = g.device.fn;
  g_given_acquire = fn.vkAcquireNextImageKHR;
  fn.vkAcquireNextImageKHR = no_acquire;
  const auto ms_since = [](Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); };
  constexpr std::chrono::milliseconds kPatience{300};
  double longest = 0.0;
  char what[320];
  // Work for the card: so many times the same memory filled. A gate that the test opens later would do as well for the
  // card, but no present may depend on a word that nobody has given yet, and Khronos' layer says so.
  backend::Buffer memory;
  expect(g.allocator.make_buffer(VkDeviceSize(64) << 20, VK_BUFFER_USAGE_TRANSFER_DST_BIT, backend::MemoryUse::kDevice, memory),
         "memory for the card's work");
  auto work = [&](uint32_t times) {
    const VkCommandBuffer cmd = g.pool.begin();
    VkMemoryBarrier after{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    after.srcAccessMask = after.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    for (uint32_t i = 0; i < times; ++i) {
      fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &after, 0, nullptr,
                              0, nullptr);
      fn.vkCmdFillBuffer(cmd, memory.handle, 0, VK_WHOLE_SIZE, i);
    }
    return g.pool.submit(cmd);
  };
  double fill_ms = 1000.0;  // the quickest of some
  for (int i = 0; i < 5; ++i) {
    const auto begun = Clock::now();
    g.device.graphics.wait(work(100));
    fill_ms = std::min(fill_ms, ms_since(begun) / 100.0);
  }
  // One frame as the program makes it (bind_render.cpp, show_frame). `busy_ms`: the card works so long before it.
  // Where the longest one's time went. Nothing is left over: each call has its part.
  enum Part { kOther, kWork, kList, kImage, kSubmit, kPresent, kCard, kLateImage, kRest, kParts };
  static const char* const kPartNames[kParts] = {
      "until the other thread was ready", "for the test's own work", "for a list of commands", "for an image or a new swap chain",
      "in the submit", "in the present and the next image", "until the card was through with all before the frame two back",
      "until it was through with that frame, which waits for its image", "for the rest"};
  std::array<double, kParts> parts{};
  double image_wait = 0.0;            // the thread that shows waited so long for an image meanwhile
  std::vector<uint64_t> given(3, 0);  // the last frames' points
  const auto where = [&] {
    std::string text;
    char one[160];
    for (uint32_t i = 0; i < kParts; ++i) {
      if (parts[i] < 0.5) continue;
      std::snprintf(one, sizeof(one), "%s%.0f ms %s", text.empty() ? "" : ", ", parts[i], kPartNames[i]);
      text += one;
    }
    std::snprintf(one, sizeof(one), "; the thread that shows waited %.0f ms for an image meanwhile", image_wait);
    return text + one;
  };
  auto frame = [&](Presenter& presenter, Shower* shower, double busy_ms = 0.0) {
    const auto begun = Clock::now();
    const double image_before = presenter.stats().image_ms;
    std::array<double, kParts> took{};
    auto from = begun;
    const auto done = [&](Part part) {
      const auto now = Clock::now();
      took[part] += std::chrono::duration<double, std::milli>(now - from).count();
      from = now;
    };
    // As wait_for_frames_in_flight waits, for the frame two back, but it says for what.
    const auto wait = [&](uint64_t point) {
      given.erase(given.begin());
      given.push_back(point);
      if (given.front()) g.device.graphics.wait(given.front() - 1);
      done(kCard);
      g.device.graphics.wait(given.front());
      done(kLateImage);
    };
    const bool late = !presenter.ready_within(std::chrono::milliseconds(100));
    done(kOther);
    if (busy_ms > 0.0) work(uint32_t(busy_ms / fill_ms));
    done(kWork);
    if (!late) as_the_game(presenter);
    done(kImage);
    VkCommandBuffer cmd = g.pool.begin();
    done(kList);
    PassTarget target;
    const bool shown = !late && presenter.begin(cmd, target);
    done(kImage);
    uint64_t point = 0;
    if (shown) {
      presenter.end(cmd, VK_NULL_HANDLE);
      const backend::Queue::Wait wait_for = presenter.wait();
      const VkSemaphore signal = presenter.signal();
      done(kRest);
      point = g.pool.submit(cmd, &wait_for, 1, &signal, 1);
      done(kSubmit);
      if (shower) {
        presenter.submitted(point);
        shower->show();
        done(kRest);
        wait(point);
        presenter.wait_for_frames_in_flight();
      } else {
        presenter.present(point);
        done(kPresent);
        wait(point);
      }
    } else {
      point = g.pool.submit(cmd);
      done(kSubmit);
      wait(point);
      presenter.hidden(point);
    }
    done(kRest);
    if (const double all = ms_since(begun); all > longest) {
      longest = all;
      parts = took;
      image_wait = presenter.stats().image_ms - image_before;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    return point;
  };
  // The word that never comes: whatever happened to the images, no submit was handed over that waits for one. A driver that has
  // such a submit in hand can lock itself at the next picture (docs/renderer-backend.md, "Nothing waits for a word").
  g_words = 0;
  const auto nothing_waits = [&](Presenter& presenter) {
    if (g_way != Way::kCardWaits)
      expect(!g_words && !presenter.image_waits() && g.device.open_word().empty(), "nothing waits for the word of an image that never comes");
  };
  uint32_t cases = 0;
  for (const bool own_thread : {true, false}) {
    for (const ShowWhen when : {ShowWhen::kAtOnce, ShowWhen::kWhenBehind}) {
      for (const char* mode : {"immediate", "mailbox", "vsync"}) {
        if (unseen_alone || (!own_thread && when != ShowWhen::kAtOnce)) continue;
        Presenter presenter;
        PresenterConfig pc = our_config(g);
        pc.present_mode = mode;
        pc.show_when = when;
        pc.image_patience = kPatience;
        std::atomic<bool> there{true};
        pc.window_there = [&] { return there.load(); };
        expect(presenter.create(g.device, g.surface, 640, 360, pc, &error), "presenter");
        expect(presenter.swapchain().by_fence(), "the program tells the card of the images");
        const VkPresentModeKHR first_mode = presenter.mode();
        std::unique_ptr<Shower> shower;
        if (own_thread) shower = std::make_unique<Shower>(presenter);
        const auto stats = [&] {  // once nobody shows
          for (int i = 0; i < 100 && !presenter.ready_within(std::chrono::milliseconds(100)); ++i) {
          }
          return presenter.stats();
        };
        const auto run = [&](uint32_t frames) {
          for (uint32_t i = 0; i < frames; ++i) frame(presenter, shower.get());
        };
        // Images in time.
        run(20);
        Presenter::Stats before = stats();
        // A frame has no picture where the one before it is not shown within 100 ms: another program's work on the card.
        // And the last picture may still wait to be shown.
        expect(before.images_lost == 0 && before.presented + before.hidden >= 19 && before.presented && !before.failures,
               "pictures before it");
        // Each image comes 40 ms late: the submits wait for it, and every picture is shown.
        backend::pretend_images(0, 40);
        run(40);
        // The card is waited for with everything held, while a picture waits for its image.
        for (int i = 0; i < 10; ++i) {
          frame(presenter, shower.get());
          i % 2 ? g.device.wait_idle() : g.device.graphics.wait_idle();
        }
        backend::pretend_images(0, 0);
        run(3);
        Presenter::Stats now = stats();
        std::snprintf(what, sizeof(what), "images 40 ms late: %llu pictures of 53, %llu waited, %llu before the last pass, %llu submits waited, %llu lost",
                      (unsigned long long)(now.presented - before.presented),
                      (unsigned long long)(now.images_late - before.images_late),
                      (unsigned long long)(now.first - before.first),
                      (unsigned long long)presenter.image_waits(), (unsigned long long)now.images_lost);
        expect(now.presented + now.hidden >= 72 && now.presented - before.presented > 25 &&
                   now.images_late + now.first > before.images_late + before.first && now.images_lost == 0 && now.rescues == 0 &&
                   (g_way == Way::kCardWaits ? presenter.image_waits() > 0 : !presenter.image_waits() && now.copied + now.first > before.copied + before.first),
               what);
        const std::string late_told = what;
        // The card is at work for longer than the patience, and the image is late too: nothing is given up. Not to be
        // told where the card was much quicker than when its work was measured.
        const double presents = stats().present_ms;
        backend::pretend_images(0, 450, 1);
        double worked = 0.0;
        std::thread watch([&, begun = Clock::now(), point = g.device.graphics.mark() + 1] {
          while (g.device.graphics.mark() < point) std::this_thread::sleep_for(std::chrono::milliseconds(1));
          g.device.graphics.wait(point);
          worked = ms_since(begun);
        });
        frame(presenter, shower.get(), 550.0);
        run(5);
        watch.join();
        now = stats();
        // Nor where the driver kept the present for as long as the card worked: then the image was asked for after it.
        expect(now.images_lost == 0 || worked < 250.0 || now.present_ms - presents > 250.0, "an image that is late with the card is not given up");
        if (late_alone) {
          std::printf("   own thread %d, when %d, %s: %s\n", own_thread, int(when), mode, late_told.c_str());
          shower.reset();
          g.device.graphics.wait_idle();
          presenter.destroy();
          ++cases;
          continue;
        }
        // One image never comes.
        run(15);
        PcLoad load;
        before = stats();
        longest = 0.0;
        backend::pretend_images(1, 0);
        auto begun = Clock::now();
        while (presenter.stats().images_lost == before.images_lost && ms_since(begun) < kNever) run(1);
        const double stood = longest;
        const std::string stood_where = where();
        run(20);
        now = stats();
        std::snprintf(what, sizeof(what),
                      "own thread %d, when %d, %s: an image that never comes: %llu lost, the longest frame %.0f ms, %llu "
                      "pictures after it, present mode %d", own_thread, int(when), mode,
                      (unsigned long long)(now.images_lost - before.images_lost), stood,
                      (unsigned long long)(now.presented - before.presented), int(presenter.mode()));
        std::printf("   %s; %s; the longest frame: %s\n", what, late_told.c_str(), stood_where.c_str());
        // The threads of the driver that end a swap chain are at the PC's mercy, and so is what comes next. Where one took more
        // than a second (4.5 and 5.8 s beside six games and ten compilers), an image may also take longer than the patience.
        // Only on a PC whose processors others fill: on any other such a time is a fault.
        double busy = load.since();
        const auto full = [&] { return stats().ended_ms > 1000.0 && busy > 0.8; };
        const auto by_others = [&] {
          const double ended = stats().ended_ms;
          if (ended > 1000.0) std::printf("   the driver took %.0f ms for the end of a swap chain, the PC was busy to %.0f%%\n", ended, 100.0 * busy);
          return ended <= 1000.0 || busy > 0.8;
        };
        expect(by_others(), "a swap chain ends within a second on a PC that is not full");
        const uint64_t lost = now.images_lost - before.images_lost;
        expect(((lost == 1 && presenter.mode() == first_mode) || (lost && full())) && stood < kNever &&
                   now.presented - before.presented >= 10, what);
        in_time(stood < 2000.0, what);
        // Seen by nobody: never another mode, and pictures as soon as it is seen again. Then seen: another one with the
        // third.
        for (const bool seen : {false, true}) {
          there.store(seen);
          for (int i = 0; i < 3; ++i) {
            before = stats();
            backend::pretend_images(1, 0);
            begun = Clock::now();
            while (presenter.stats().images_lost == before.images_lost && ms_since(begun) < kNever) run(1);
            if (!seen) {
              const uint64_t shown = stats().presented;
              run(5);
              expect(stats().presented == shown, "no picture for a window that nobody sees");
              there.store(true);
              run(5);
              expect(stats().presented > shown, "and pictures again once it is seen");
              there.store(i == 2);
            }
            run(5);
          }
          run(5);
          now = stats();
          busy = std::max(busy, load.since());
          expect((presenter.mode() != first_mode) == seen || full(), seen ? "another present mode after three" : "the same mode");
          expect(by_others(), "a swap chain ends within a second on a PC that is not full");
          expect(now.presented - before.presented >= 8, "and pictures");
        }
        // The player's V-Sync asks for the mode again.
        presenter.set_vsync(first_mode == VK_PRESENT_MODE_FIFO_KHR ? 0 : 1);
        run(5);
        expect((presenter.mode() == VK_PRESENT_MODE_FIFO_KHR) == (first_mode != VK_PRESENT_MODE_FIFO_KHR), "V-Sync asks again");
        shower.reset();
        nothing_waits(presenter);
        g.device.graphics.wait_idle();
        presenter.destroy();
        ++cases;
      }
    }
  }
  // The driver answers "none yet" for ever when it is asked for the next image.
  if (!late_alone && !unseen_alone) {
    Presenter presenter;
    PresenterConfig pc = our_config(g);
    pc.present_mode = "immediate";
    pc.image_patience = kPatience;
    pc.window_there = [] { return true; };
    expect(presenter.create(g.device, g.surface, 640, 360, pc, &error), "presenter");
    auto shower = std::make_unique<Shower>(presenter);
    for (int i = 0; i < 10; ++i) frame(presenter, shower.get());
    longest = 0.0;
    g_no_more_images.store(true);
    const auto begun = Clock::now();
    while (presenter.stats().images_lost == 0 && ms_since(begun) < kNever) frame(presenter, shower.get());
    g_no_more_images.store(false);
    const double after = ms_since(begun), stood = longest;
    const std::string stood_where = where();
    for (int i = 0; i < 20; ++i) frame(presenter, shower.get());
    shower.reset();
    std::printf("   no next image at all: given up after %.0f ms, the longest frame %.0f ms, %llu pictures; the longest frame: %s\n",
                after, stood, (unsigned long long)presenter.stats().presented, stood_where.c_str());
    expect(presenter.stats().images_lost <= 3 && stood < kNever && presenter.stats().presented >= 25,
           "the frames go on without an image, and the pictures come back");
    nothing_waits(presenter);
    in_time(stood < 1000.0, "a frame without an image is a short one");
    g.device.graphics.wait_idle();
    presenter.destroy();
    ++cases;
  }
  // A desktop holds back the images of a window for as long as nobody sees it (Wayland with V-Sync): the driver gives none,
  // or gives them and says that they are not free yet. The program knows that nobody sees it, or it does not.
  for (const bool none : {true, false}) {
    for (const bool known : {true, false}) {
      if (late_alone) break;
      Presenter presenter;
      PresenterConfig pc = our_config(g);
      pc.present_mode = "vsync";
      pc.image_patience = known ? std::chrono::milliseconds(2000) : kPatience;
      std::atomic<bool> there{true};
      pc.window_there = [&] { return there.load(); };
      expect(presenter.create(g.device, g.surface, 640, 360, pc, &error), "presenter");
      const VkPresentModeKHR first_mode = presenter.mode();
      auto shower = std::make_unique<Shower>(presenter);
      for (int i = 0; i < 20; ++i) frame(presenter, shower.get());
      const uint64_t before = presenter.stats().presented;
      g_gave_no_image = g_new_chains = 0;
      there.store(!known);
      none ? g_no_more_images.store(true) : backend::pretend_images(0, 60000);
      longest = 0.0;
      uint32_t frames = 0;
      auto begun = Clock::now();
      for (; ms_since(begun) < away_s * 1000.0; ++frames) frame(presenter, shower.get());
      const double stood = longest;
      const std::string stood_where = where();
      const uint64_t lines = g_gave_no_image, chains = g_new_chains, lost = presenter.stats().images_lost;
      none ? g_no_more_images.store(false) : backend::pretend_images(0, 0);
      const VkPresentModeKHR mode = presenter.mode();
      there.store(true);
      const uint64_t shown = presenter.stats().presented;
      begun = Clock::now();
      while (presenter.stats().presented < shown + 3 && ms_since(begun) < kNever) frame(presenter, shower.get());
      const double back = ms_since(begun);
      shower.reset();
      std::snprintf(what, sizeof(what),
                    "nobody sees the window for %.0f s, %s, %s: %llu lost, %llu lines, %llu swap chains told, the longest frame "
                    "%.0f ms, pictures again after %.0f ms",
                    away_s, none ? "no images" : "images not free", known ? "known" : "not known", (unsigned long long)lost,
                    (unsigned long long)lines, (unsigned long long)chains, stood, back);
      std::printf("   %s; %u frames, %llu pictures before it; the longest frame: %s\n", what, frames, (unsigned long long)before,
                  stood_where.c_str());
      if (known)
        expect(lines == 1 && lost <= 1 + uint64_t(away_s / 10.0) && mode == first_mode && stood < kNever && back < kNever, what);
      else
        expect(lines >= 1 && lines <= 7 && chains <= 14 && stood < kNever && back < kNever, what);
      in_time(stood < 1000.0 && back < (known ? 1500.0 : 6000.0), what);
      nothing_waits(presenter);
      g.device.graphics.wait_idle();
      presenter.destroy();
      ++cases;
    }
  }
  // The thread that shows has two images at a time and loses one, while the thread that draws goes on: the swap chain is
  // never destroyed while the other thread is in a call with it, and no picture goes to one that is gone.
  for (const ShowWhen when : {ShowWhen::kDone, ShowWhen::kNearlyDone, ShowWhen::kWhenBehind}) {
    if (late_alone || unseen_alone) break;
    Presenter presenter;
    PresenterConfig pc = our_config(g);
    pc.present_mode = "immediate";
    pc.show_when = when;
    pc.images = 4;
    pc.image_patience = std::chrono::milliseconds(100);
    pc.window_there = [] { return true; };
    expect(presenter.create(g.device, g.surface, 640, 360, pc, &error), "presenter");
    g_drawing = std::this_thread::get_id();
    g_watched = &presenter;
    g_calls_with_it = g_destroyed_under = 0;
    g_given_destroy = std::exchange(fn.vkDestroySwapchainKHR, watched_destroy);
    g_given_present = std::exchange(fn.vkQueuePresentKHR, watched_present);
    g_given_wait = std::exchange(fn.vkWaitForFences, watched_wait);
    auto shower = std::make_unique<Shower>(presenter);
    const uint32_t losses = away_s > 10.0 ? 100 : 10;
    uint32_t most = 0;
    const auto begun = Clock::now();
    for (uint32_t i = 0; i < losses && ms_since(begun) < 120000.0; ++i) {
      const uint64_t before = presenter.stats().images_lost;
      // More pictures than a swap chain has at once, or it would count as the same loss again, which is tried in peace.
      for (uint32_t f = 7 + g_rng() % 6; f; --f) frame(presenter, shower.get());
      backend::pretend_images(1, 0);
      while (presenter.stats().images_lost == before && ms_since(begun) < 120000.0) {
        frame(presenter, shower.get(), g_rng() % 3 ? 0.0 : 3.0);
        most = std::max(most, presenter.held());
      }
    }
    for (int i = 0; i < 30; ++i) frame(presenter, shower.get());
    shower.reset();
    const Presenter::Stats now = presenter.stats();
    std::snprintf(what, sizeof(what), "when %d: %llu images lost, %u held at the most, %llu pictures, %llu times under the other "
                  "thread's hands", int(when), (unsigned long long)now.images_lost, most, (unsigned long long)now.presented,
                  (unsigned long long)g_destroyed_under.load());
    std::printf("   two images: %s\n", what);
    expect(now.images_lost >= losses && most == (g_way == Way::kCardWaits ? 1 : 2) && !g_destroyed_under && now.presented > losses, what);
    nothing_waits(presenter);
    g.device.graphics.wait_idle();
    presenter.destroy();
    g_watched = nullptr;
    fn.vkDestroySwapchainKHR = g_given_destroy;
    fn.vkQueuePresentKHR = g_given_present;
    fn.vkWaitForFences = g_given_wait;
    ++cases;
  }
  // A driver whose wait ends early and whose images do not come after a whole wait either: the driver's own way after some.
  if (std::strstr(words, "wait_early")) {
    Presenter presenter;
    PresenterConfig pc = our_config(g);
    pc.present_mode = "vsync";
    pc.image_patience = kPatience;
    pc.window_there = [] { return true; };
    expect(presenter.create(g.device, g.surface, 640, 360, pc, &error), "presenter");
    auto shower = std::make_unique<Shower>(presenter);
    for (int i = 0; i < 10; ++i) frame(presenter, shower.get());
    backend::pretend_images(0, 60000);
    const auto begun = Clock::now();
    while (presenter.swapchain().by_fence() && ms_since(begun) < 20000.0) frame(presenter, shower.get());
    const double after = ms_since(begun);
    const uint64_t lost = presenter.stats().images_lost, shown = presenter.stats().presented;
    for (int i = 0; i < 60; ++i) frame(presenter, shower.get());
    shower.reset();
    std::snprintf(what, sizeof(what), "the driver's way after %llu images that never came, %.0f ms: %llu pictures of 60 then, %llu more lost",
                  (unsigned long long)lost, after, (unsigned long long)(presenter.stats().presented - shown),
                  (unsigned long long)(presenter.stats().images_lost - lost));
    std::printf("   %s\n", what);
    expect(!presenter.swapchain().by_fence() && presenter.stats().presented - shown >= 50 && presenter.stats().images_lost == lost, what);
    backend::pretend_images(0, 0);
    g.device.graphics.wait_idle();
    presenter.destroy();
    ++cases;
  }
  // The old way, whose card stands until the driver's word is there. The word here is a submit of the queue that shows,
  // which waits for a gate of this test. (A semaphore that nobody means to signal holds up nothing with NVIDIA's driver.)
  // Not under Khronos' layer, which tells that this breaks a rule.
  if (g.device.presenter.valid() && !g.instance.debug_utils && !late_alone && g_way == Way::kCardWaits) {
    Presenter presenter;
    PresenterConfig pc = our_config(g);
    pc.image_fence = false;
    pc.acquire_ahead = false;
    expect(presenter.create(g.device, g.surface, 640, 360, pc, &error), "presenter");
    expect(!presenter.swapchain().by_fence(), "the driver tells the card of the images");
    for (int i = 0; i < 5; ++i) frame(presenter, nullptr);
    backend::pretend_images(1, 0);
    VkCommandBuffer cmd = g.pool.begin();
    PassTarget target;
    expect(presenter.begin(cmd, target), "an image, says the driver");
    presenter.end(cmd, VK_NULL_HANDLE);
    const backend::Queue::Wait wait = presenter.wait();
    const VkSemaphore signal = presenter.signal();
    VkSemaphoreTypeCreateInfo counts{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    counts.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    const VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &counts};
    VkSemaphore gate = VK_NULL_HANDLE;
    expect(fn.vkCreateSemaphore(g.device.handle, &info, nullptr, &gate) == VK_SUCCESS, "a gate");
    const uint64_t opened = 1, nothing = 0;
    const VkPipelineStageFlags all = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkTimelineSemaphoreSubmitInfo values{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    values.waitSemaphoreValueCount = values.signalSemaphoreValueCount = 1;
    values.pWaitSemaphoreValues = &opened, values.pSignalSemaphoreValues = &nothing;
    VkSubmitInfo word{VK_STRUCTURE_TYPE_SUBMIT_INFO, &values};
    word.waitSemaphoreCount = word.signalSemaphoreCount = 1;
    word.pWaitSemaphores = &gate, word.pWaitDstStageMask = &all, word.pSignalSemaphores = &wait.semaphore;
    fn.vkQueueSubmit(g.device.presenter.handle, 1, &word, VK_NULL_HANDLE);
    const uint64_t point = g.pool.submit(cmd, &wait, 1, &signal, 1);
    const bool stands = !g.device.graphics.wait(point, 1'000'000'000);
    expect(stands, "the card stands for a second and would for ever");
    VkSemaphoreSignalInfo open{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
    open.semaphore = gate, open.value = opened;
    fn.vkSignalSemaphore(g.device.handle, &open);
    expect(g.device.graphics.wait(point, 5'000'000'000), "until the word is there");
    presenter.present(point);
    std::printf("   the old way: the card %s\n", stands ? "stands" : "goes on");
    g.device.wait_idle();
    fn.vkDestroySemaphore(g.device.handle, gate, nullptr);
    presenter.destroy();
    ++cases;
  }
  std::printf("lost images (%s), %s: %u cases, %llu images that never came\n", words, way(), cases,
              (unsigned long long)backend::pretend_images_lost());
  g.allocator.destroy(memory);
  g.destroy();
#endif
}

// What holds the pictures of a healthy PC for long: a window that was never shown, one on a desktop that is not on the
// screen (as every window is behind the lock screen), and one that is minimized there. The program does not say that nobody
// sees it. Then no submit may wait for long, or the card would be taken for one that stands (Queue::look_for_stop).
void test_still_windows(double seconds) {
#if defined(_WIN32)
  enum Way { kNeverShown, kOtherDesktop, kMinimized };
  static const char* const kNames[] = {"never shown", "on a desktop that is not shown", "minimized there"};
  for (const Way way : {kNeverShown, kOtherDesktop, kMinimized})
    for (const char* mode : {"immediate", "mailbox", "vsync"}) {
      const uint64_t stood = g_stood.load();
      uint32_t frames = 0, pictures = 0;
      double longest = 0.0;
      // A thread that has no window yet may go to another desktop, and its windows are there.
      std::thread run([&] {
        const HDESK desktop = way == kNeverShown ? nullptr
                                                 : CreateDesktopW(L"bf_present_test", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
        if (way != kNeverShown && (!desktop || !SetThreadDesktop(desktop)))
          return void(std::printf("FAIL no desktop of its own: %lu\n", GetLastError())), void(++g_failures);
        Gpu g;
        std::string error;
        if (!g.create(error) || !g.windowed) return std::printf("   no window (%s)\n", error.c_str()), g.destroy();
        backend::set_log(count_lines);
        if (way != kNeverShown) ShowWindow(g.hwnd, way == kMinimized ? SW_SHOWMINNOACTIVE : SW_SHOWNOACTIVATE);
        Presenter presenter;
        PresenterConfig pc = our_config(g);
        pc.present_mode = mode;
        expect(presenter.create(g.device, g.surface, 640, 360, pc, &error), "presenter of a window that nobody sees");
        {
          Shower shower(presenter);
          std::vector<uint64_t> given(3, 0);
          const auto begun = std::chrono::steady_clock::now();
          for (auto last = begun; last - begun < std::chrono::duration<double>(seconds); ++frames) {
            const bool ready = presenter.ready_within(std::chrono::milliseconds(100));
            if (ready) as_the_game(presenter);
            const VkCommandBuffer cmd = g.pool.begin();
            PassTarget target;
            if (ready && presenter.begin(cmd, target)) {
              presenter.end(cmd, VK_NULL_HANDLE);
              const backend::Queue::Wait wait = presenter.wait();
              const VkSemaphore signal = presenter.signal();
              given.push_back(g.pool.submit(cmd, &wait, 1, &signal, 1));
              presenter.submitted(given.back());
              shower.show();
              ++pictures;
            } else {
              given.push_back(g.pool.submit(cmd));
              presenter.hidden(given.back());
            }
            given.erase(given.begin());
            g.device.graphics.wait(given.front());
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
            const auto now = std::chrono::steady_clock::now();
            longest = std::max(longest, std::chrono::duration<double, std::milli>(now - last).count());
            last = now;
          }
          for (int i = 0; i < 100 && !presenter.ready_within(std::chrono::milliseconds(100)); ++i) {
          }
        }
        g.device.wait_idle();
        presenter.destroy();
        g.destroy();
        if (desktop) CloseDesktop(desktop);
      });
      run.join();
      char what[240];
      std::snprintf(what, sizeof(what), "a window %s for %.0f s, %s: %u frames, %u pictures, the longest frame %.0f ms, %llu lines "
                    "of a card that stood", kNames[way], seconds, mode, frames, pictures, longest,
                    (unsigned long long)(g_stood.load() - stood));
      std::printf("   %s\n", what);
      expect(frames && longest < 10'000.0, what);  // a third of what counts as for good
    }
#else
  (void)seconds;
#endif
}

// The images come 40 ms late, each of them. Whoever draws goes on and gets no further ahead than with the card that waits, no
// submit waits for a word of ours, and every picture is shown. The same without memory for a picture of our own: then that
// thread waits itself. And a picture that is shown while another submit waits for a word is refused.
PFN_vkCreateImage g_given_create_image = nullptr;
VKAPI_ATTR VkResult VKAPI_CALL no_image(VkDevice, const VkImageCreateInfo*, const VkAllocationCallbacks*, VkImage*) {
  return VK_ERROR_OUT_OF_DEVICE_MEMORY;
}

void test_in_order(const char* words) {
#if defined(_WIN32)
  Gpu g;
  std::string error;
  if (!g.create(error, words) || !g.windowed || !g.device.graphics.timeline) {
    std::printf("in order (%s): no window or no timeline semaphores (%s)\n", words, error.c_str());
    return g.destroy();
  }
  backend::set_log(count_lines);
  backend::Functions& fn = g.device.fn;
  using Clock = std::chrono::steady_clock;
  const auto ms_since = [](Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); };
  constexpr uint32_t kFrames = 30;
  constexpr double kLate = 40.0;
  g_way = Way::kInOrder;
  g_words = 0;
  char what[300];
  // The last two wait before the last pass, as the game does (Presenter::wait_first): with V-Sync for the image itself, else for
  // a moment.
  enum { kRoom, kNoRoom, kFirst, kFirstVsync };
  static const char* const kNames[] = {"with room", "without memory", "a moment first", "V-Sync, first"};
  for (const int part : {kRoom, kNoRoom, kFirst, kFirstVsync}) {
    const bool room = part != kNoRoom, first = part >= kFirst;
    Presenter presenter;
    PresenterConfig pc = our_config(g);
    pc.present_mode = part == kFirstVsync ? "vsync" : "immediate";
    expect(presenter.create(g.device, g.surface, 640, 360, pc, &error), "presenter");
    if (!room) g_given_create_image = std::exchange(fn.vkCreateImage, no_image);
    auto shower = std::make_unique<Shower>(presenter);
    // Until the thread that shows is through with every picture.
    const auto shown = [&] {
      while (presenter.stats().presented + presenter.stats().failures < presenter.frames() - presenter.stats().hidden)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      presenter.ready_within(std::chrono::milliseconds(1000));
      return presenter.stats();
    };
    double in_begin = 0.0;
    uint64_t ahead = 0;
    uint32_t words_open = 0;
    const auto frame = [&](const backend::Queue::Wait* held = nullptr) {
      presenter.ready_within(std::chrono::milliseconds(1000));
      if (first && presenter.image_late()) presenter.wait_first(std::chrono::microseconds(1000));
      const VkCommandBuffer cmd = g.pool.begin();
      PassTarget target;
      const auto begun = Clock::now();
      const bool drawn = presenter.begin(cmd, target);
      in_begin = std::max(in_begin, ms_since(begun));
      if (!drawn) return presenter.hidden(g.pool.submit(cmd)), void();
      presenter.end(cmd, VK_NULL_HANDLE);
      const backend::Queue::Wait waits[2] = {presenter.wait(), held ? *held : backend::Queue::Wait()};
      const VkSemaphore signal = presenter.signal();
      presenter.submitted(g.pool.submit(cmd, waits, held ? 2 : 1, &signal, 1));
      words_open += !g.device.open_word().empty();
      shower->show();
      presenter.wait_for_frames_in_flight();
      ahead = std::max(ahead, presenter.frames() - presenter.stats().presented);
    };
    for (int i = 0; i < 5; ++i) frame();
    const Presenter::Stats before = shown();
    backend::pretend_images(0, int(kLate));
    in_begin = 0.0;
    ahead = 0;
    const auto begun = Clock::now();
    for (uint32_t i = 0; i < kFrames; ++i) frame();
    const double took = ms_since(begun);
    Presenter::Stats now = shown();
    std::snprintf(what, sizeof(what), "in order (%s), %s: %llu of %u pictures shown, %llu of them copied, %llu with a wait of the "
                  "thread that draws, %.1f ms at most in begin, %.1f ms a frame, %llu ahead at most", words, kNames[part],
                  (unsigned long long)(now.presented - before.presented), kFrames,
                  (unsigned long long)(now.copied - before.copied), (unsigned long long)(now.not_copied - before.not_copied),
                  in_begin, took / kFrames, (unsigned long long)ahead);
    std::printf("%s\n", what);
    expect(now.presented - before.presented == kFrames && !now.failures && !now.images_lost && !words_open &&
               !presenter.image_waits() && ahead <= kMaxFramesInFlight + 1, what);
    // The images are asked for one after the other, so none is there before the last one's time is over.
    expect(took > kLate * (kFrames - 4) / 2, "the game does not run ahead of the window");
    if (part == kFirstVsync) {
      expect(now.first - before.first >= kFrames - 3 && now.first_there - before.first_there >= kFrames - 3 &&
                 now.copied - before.copied <= 3 && !now.not_copied, "with V-Sync the image is waited for, and nothing is copied");
    } else if (room) {
      expect(now.copied - before.copied >= kFrames - 3 && !now.not_copied, "late pictures are copied");
      in_time(in_begin < kLate / 2, "whoever draws does not wait for the window");
    } else {
      expect(!now.copied && now.not_copied >= kFrames - 3, "without a picture of our own whoever draws waits");
      fn.vkCreateImage = g_given_create_image;
    }
    backend::pretend_images(0, 0);
    if (part == kRoom) {
      // A submit of the same frame waits for a gate: the driver may not hear of its picture.
      VkSemaphoreTypeCreateInfo counts{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
      counts.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
      const VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &counts};
      VkSemaphore gate = VK_NULL_HANDLE;
      expect(fn.vkCreateSemaphore(g.device.handle, &info, nullptr, &gate) == VK_SUCCESS, "a gate");
      const backend::Queue::Wait held{gate, 1};
      expect(!g_words, "nothing waited for a word before");
      frame(&held);
      now = shown();
      expect(now.failures == 1 && g_words, "a picture that waits for a word is refused, and the log says so");
      const VkSemaphoreSignalInfo open{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, nullptr, gate, 1};
      expect(fn.vkSignalSemaphore(g.device.handle, &open) == VK_SUCCESS, "the gate opens");
      for (int i = 0; i < 10; ++i) frame();
      expect(shown().presented >= now.presented + 8, "and pictures again, with a new swap chain");
      g.device.wait_idle();
      fn.vkDestroySemaphore(g.device.handle, gate, nullptr);
    }
    shower.reset();
    g.device.graphics.wait_idle();
    presenter.destroy();
  }
  g.device.wait_idle();
  g.destroy();
#else
  (void)words;
#endif
}

// The driver takes the program's word that an image is there, and the submit that waits for it stands all the same: the
// queue tells it once more (Queue::look_for_stop). `for_good`: that word is lost too. Then the device counts as lost and
// every wait has an end. It is the last test of the process: nothing of such a device can be destroyed.
void test_lost_signals(bool for_good) {
#if defined(_WIN32)
  Gpu& g = *new Gpu;
  std::string error;
  if (!g.create(error, for_good ? "image_late=0,signal_lost=15,signal_deaf=600000" : "image_late=0,signal_lost=15") ||
      !g.windowed || !g.device.graphics.timeline) {
    std::printf("lost signals: no window or no timeline semaphores (%s)\n", error.c_str());
    return g.destroy();
  }
  backend::set_log(count_lines);
  backend::pretend_images(0, 8);  // so that every submit waits for its image
  Presenter& presenter = *new Presenter;
  PresenterConfig pc;
  pc.in_order = false;  // in the way by default there is no such signal that could be lost
  pc.present_mode = "immediate";
  expect(presenter.create(g.device, g.surface, 640, 360, pc, &error), "presenter of the lost signals");
  const auto ms_since = [](std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
  };
  double longest = 0.0;
  uint32_t after = 0;  // frames of a game that runs on without a card
  uint64_t given_last = 0;
  {
    Shower shower(presenter);
    std::vector<uint64_t> given(3, 0);
    for (int i = 0; i < 80 && after < 10; ++i) {
      const auto begun = std::chrono::steady_clock::now();
      const bool ready = presenter.ready_within(std::chrono::milliseconds(2000));
      const VkCommandBuffer cmd = g.pool.begin();
      PassTarget target;
      if (ready && presenter.begin(cmd, target)) {
        presenter.end(cmd, VK_NULL_HANDLE);
        const backend::Queue::Wait wait = presenter.wait();
        const VkSemaphore signal = presenter.signal();
        given.push_back(g.pool.submit(cmd, &wait, 1, &signal, 1));
        presenter.submitted(given.back());
        shower.show();
      } else {
        given.push_back(g.pool.submit(cmd));
        presenter.hidden(given.back());
      }
      given_last = std::max(given_last, given.back());  // 0 once the device is lost
      given.erase(given.begin());
      g.device.graphics.wait(given.front());  // the frame two back, as the game does
      longest = std::max(longest, ms_since(begun));
      after += g.device.lost();
    }
    for (int i = 0; i < 100 && !presenter.ready_within(std::chrono::milliseconds(100)); ++i) {
    }
    g.device.graphics.wait(given.back());
  }
  if (for_good) {
    const auto begun = std::chrono::steady_clock::now();
    g.device.graphics.wait_idle();
    g.device.wait_idle();
    const double idle = ms_since(begun);
    std::printf("signals lost for good: the device is lost after %.1f s, %u frames without it, %.1f ms for two waits\n",
                longest / 1000.0, after, idle);
    expect(g.device.lost() && g.device.stuck() && longest > 10'000.0 && longest < 40'000.0 && after == 10,
           "a card that stands for good counts as lost");
    expect(idle < 1000.0, "and nobody waits for it");
    // The process may end only when the real card does not stand any more (Queue::let_go).
    // `passed` says yes for a lost device, so the card is asked itself.
    uint64_t value = 0;
    g.device.fn.vkGetSemaphoreCounterValue(g.device.handle, g.device.graphics.after(given_last).semaphore, &value);
    std::printf("the submits still out: the last one is %llu, the card has done %llu\n", (unsigned long long)given_last,
                (unsigned long long)value);
    expect(given_last && value >= given_last, "and the submits have come to their end");
    return;
  }
  const Presenter::Stats stats = presenter.stats();
  char what[200];
  std::snprintf(what, sizeof(what), "lost signals: %llu lost, %llu times the card went on when it was told once more, %llu of 80 "
                "pictures, %llu images lost, the longest frame %.0f ms", (unsigned long long)g_signals_lost.load(),
                (unsigned long long)g_went_on.load(), (unsigned long long)stats.presented,
                (unsigned long long)stats.images_lost, longest);
  std::printf("%s\n", what);
  expect(g_signals_lost.load() >= 2 && g_went_on.load() >= 1 && stats.presented >= 75 && stats.images_lost == 0, what);
  presenter.destroy();
  delete &presenter;
  g.destroy();
  delete &g;
#else
  (void)for_good;
#endif
}

// A call into the driver that never comes back: a submit, a present or the question for the next image. The thread that made
// it holds the queue, the one that draws waits for the queue or for a picture, and nobody waits for the card. The watch
// (backend/watch.h) needs none of them: a line after 0.5 and 3 s, and after 30 s the device counts as lost, by a thread
// that nobody can hold up. A window that nobody sees may hold up a present or an image for as long as it likes, and a
// screen that is off any call. One that comes back in time ends nothing, and there are pictures again.
enum class Ends { kGame, kOnceSeen, kOnceScreenOn, kComesBack };
#if defined(_WIN32)
std::atomic<int64_t> g_told_at[3]{}, g_lost_at{0};  // ms since the call stood: the first two lines, the end
std::chrono::steady_clock::time_point g_stands_since;
int64_t ms_it_stands() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - g_stands_since).count();
}
void time_lines(int level, const char* text) {
  if (std::strstr(text, "does not come back")) g_stands_since = std::chrono::steady_clock::now();
  if (std::strstr(text, "the card stood: vk") == text && std::strstr(text, "has not come back"))
    for (auto& at : g_told_at)
      if (int64_t none = 0; at.compare_exchange_strong(none, ms_it_stands())) break;
  count_lines(level, text);
}
#endif
void test_call_that_stands(const char* words, Ends ends) {
#if defined(_WIN32)
  Gpu& g = *new Gpu;  // of a device that counts as lost this way nothing is destroyed
  std::string error;
  if (!g.create(error, words) || !g.windowed) {
    std::printf("%s: no window (%s)\n", words, error.c_str());
    return;
  }
  for (auto& at : g_told_at) at = 0;
  g_lost_at = 0;
  g_words = 0;
  g_stands_since = std::chrono::steady_clock::now();
  backend::set_log(time_lines);
  g.device.when_lost([] { g_lost_at = ms_it_stands(); });
  Presenter& presenter = *new Presenter;
  PresenterConfig pc = our_config(g);
  pc.present_mode = "immediate";
  expect(presenter.create(g.device, g.surface, 640, 360, pc, &error), "presenter of a call that stands");
  std::atomic<bool> stop{false};
  std::atomic<uint32_t> after{0};
  std::thread draws([&] {
    Shower shower(presenter);
    while (!stop) {
      const bool ready = presenter.ready_within(std::chrono::milliseconds(50));
      if (ready) as_the_game(presenter);
      const VkCommandBuffer cmd = g.pool.begin();
      PassTarget target;
      if (cmd && ready && presenter.begin(cmd, target)) {
        presenter.end(cmd, VK_NULL_HANDLE);
        const backend::Queue::Wait wait = presenter.wait();
        const VkSemaphore signal = presenter.signal();
        presenter.submitted(g.pool.submit(cmd, &wait, 1, &signal, 1));
        shower.show();
      } else if (cmd) {
        presenter.hidden(g.pool.submit(cmd));
      }
      after += g.device.lost();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  });
  const auto wait_for = [&](std::atomic<int64_t>& at, int64_t most) {
    while (!at.load() && ms_it_stands() < most) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return at.load();
  };
  const int64_t first = wait_for(g_told_at[0], 5000), second = wait_for(g_told_at[1], 8000);
  if (ends == Ends::kComesBack) {
    const auto pictures = [&] { return presenter.stats().presented; };
    const auto shows = [&](uint64_t more) {  // so many pictures from now on
      const auto begun = std::chrono::steady_clock::now();
      const uint64_t before = pictures();
      while (pictures() < before + more && std::chrono::steady_clock::now() - begun < std::chrono::seconds(20))
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      return pictures() >= before + more;
    };
    const bool again = shows(20);  // the first of them once the call is back
    const int64_t back = ms_it_stands();
    std::printf("%s: told after %.1f and %.1f s, 20 pictures more after %.1f s\n", words, double(first) / 1000.0,
                double(second) / 1000.0, double(back) / 1000.0);
    expect(first >= 400 && first < 1200 && second >= 2800 && second < 3800, "a call that stands is told");
    expect(again && !g.device.lost() && !g_lost_at, "a call that comes back in time ends nothing, and there are pictures again");
    stop = true;
    draws.join();
    expect(!g_words && !presenter.image_waits(), "and nothing waited for a word meanwhile");
    g.device.wait_idle();
    presenter.destroy();
    delete &presenter;
    g.destroy();
    delete &g;
    return;
  }
  expect(g.device.stands() && !g.device.stuck(), "a call that stands is known at the program's end");
  int64_t lost = wait_for(g_lost_at, 33'000);
  if (ends != Ends::kGame) {
    expect(!lost && !g.device.lost(), ends == Ends::kOnceSeen ? "a call that waits for a window nobody sees ends nothing"
                                                              : "a call that stands while the screen is off ends nothing");
    ends == Ends::kOnceSeen ? backend::pretend_seen(true) : backend::pretend_screen_off(false);
    lost = wait_for(g_lost_at, 60'000);
  }
  std::printf("%s: told after %.1f and %.1f s, the device is lost after %.1f s\n", words, double(first) / 1000.0,
              double(second) / 1000.0, double(lost) / 1000.0);
  expect(first >= 400 && first < 1200 && second >= 2800 && second < 3800, "a call that stands is told");
  expect(ends != Ends::kGame ? lost > 40'000 && lost < 52'000 : lost > 29'000 && lost < 33'000, "and ends the game");
  expect(g.device.lost() && g.device.stuck(), "the device counts as lost");
  const auto begun = std::chrono::steady_clock::now();
  g.device.end_of_program();
  expect(std::chrono::steady_clock::now() - begun < std::chrono::seconds(1), "and the program can end meanwhile");
  backend::pretend_comes_back();
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  expect(!g.device.watch()->stands(), "a call that came back stands no more");
  stop = true;
  draws.join();
  std::printf("   %u frames went on without a card\n", after.load());
  expect(after > 0, "whoever stood goes on when it comes back");
#else
  (void)words, (void)ends;
#endif
}

}  // namespace

int main(int argc, char** argv) {
  uint32_t rounds = 2000, seed = 1;
  bool gpu = true;
  std::string nxr_dir;
  // --lost: the images that never come, and nothing else of the card's. --late: those that come late, alone. --unseen: a
  // window that nobody sees, alone.
  bool lost_alone = false, late_alone = false, unseen_alone = false, signals_alone = false;  // --signals: the old way's lost signals
  bool order_alone = false;  // --order: test_in_order, and nothing else
  bool calls_alone = false;  // --calls: calls into the driver that never come back, and nothing else
  double still_s = 0.0;  // --still <seconds>: windows that nobody sees, for so long each, and nothing else
  int only = -1;  // --only cas, fsr or nis: rounds of the chain with this filter, and nothing else
  int most_s = 0;  // --most <seconds>: the test's own time (end_in)
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--only" && i + 1 < argc) {
      const std::string name = argv[++i];
      only = name == "fsr" ? 1 : name == "nis" ? 2 : 0;
      continue;
    }
    if (a == "--rounds" && i + 1 < argc) rounds = uint32_t(std::atoi(argv[++i]));
    else if (a == "--seed" && i + 1 < argc) seed = uint32_t(std::atoi(argv[++i]));
    else if (a == "--nxr" && i + 1 < argc) nxr_dir = argv[++i];
    else if (a == "--no-gpu") gpu = false;
    else if (a == "--lost") lost_alone = true;
    else if (a == "--late") lost_alone = late_alone = true;
    else if (a == "--unseen") lost_alone = unseen_alone = true;
    else if (a == "--signals") lost_alone = signals_alone = true;
    else if (a == "--before") g_ways.push_back(Way::kCardWaits);
    else if (a == "--order") lost_alone = order_alone = true;
    else if (a == "--calls") lost_alone = calls_alone = true;
    else if (a == "--still" && i + 1 < argc) still_s = std::atof(argv[++i]), lost_alone = true;
    else if (a == "--times") g_times = true;
    else if (a == "--most" && i + 1 < argc) most_s = std::atoi(argv[++i]);
  }
  std::setvbuf(stdout, nullptr, _IONBF, 0);  // nothing lost should a check crash
  if (most_s > 0) end_in(std::chrono::seconds(most_s));
  g_rng.seed(seed);
  std::printf("-- seed %u\n", seed);
  test_rules(rounds);
  test_last_front();
  test_lost_rules();
  if (gpu && !lost_alone) {
    Gpu g;
    std::string error;
    if (!g.create(error)) {
      std::printf("FAIL the GPU: %s\n", error.c_str());
      return 1;
    }
    std::printf("GPU: %s\n", g.device.properties.deviceName);
    Reference ref;
    if (!ref.create(g, nxr_dir)) {
      std::printf("FAIL NativeXRenderer's shaders in %s\n", nxr_dir.c_str());
      return 1;
    }
    test_chain(g, ref, std::max<uint32_t>(rounds / 20, 20), only);
    if (only < 0) {
      test_overlay(g, ref, std::max<uint32_t>(rounds / 20, 20));
      for (const Way way : g_ways) {
        g_way = way;
        test_pregame(g, ref, std::max<uint32_t>(rounds / 200, 4));
        test_presenter(g, 4);
        test_frames_in_flight(g);
        test_refusals(g);
        test_wait_for_image(g);
      }
      test_card_timer(g);
      test_show_when();
      time_copies(g);
    }
    g.device.wait_idle();
    ref.destroy();
    g.destroy();
  }
  // Last of all: another card stays for the rest of the process.
  const auto calls_that_come_back = [] {
    for (const char* words : {"submit_stands=300,stands_ms=4000", "present_stands=100,seen,stands_ms=4000", "acquire_stands=100,seen,stands_ms=4000"})
      test_call_that_stands(words, Ends::kComesBack);
  };
  if (gpu && calls_alone) {
    calls_that_come_back();
    test_call_that_stands("submit_stands=300", Ends::kGame);
    test_call_that_stands("present_stands=100,seen", Ends::kGame);
    test_call_that_stands("acquire_stands=100", Ends::kOnceSeen);
    test_call_that_stands("submit_stands=300,screen_off", Ends::kOnceScreenOn);
    std::printf("%llu checks, %d failed\n", (unsigned long long)g_checks, g_failures);
    return g_failures ? 1 : 0;
  }
  if (gpu && still_s > 0.0) {
    test_still_windows(still_s);
    std::printf("%llu checks, %d failed\n", (unsigned long long)g_checks, g_failures);
    return g_failures ? 1 : 0;
  }
  if (gpu && only < 0) {
    if (!lost_alone) test_still_windows(1.0);
    const double away_s = lost_alone && !unseen_alone ? 20.0 : 5.0;
    if (!lost_alone) calls_that_come_back();
    if (!signals_alone && !unseen_alone) {
      test_in_order("image_late=0");
      test_in_order("image_late=0,one_queue");
    }
    if (!signals_alone && !order_alone) {
      for (const Way way : g_ways) {
        if (way == Way::kCopyAll) continue;
        g_way = way;
        test_lost_images("image_late=0", late_alone, unseen_alone, away_s);
        test_lost_images("image_late=0,one_queue", late_alone, unseen_alone, away_s);
        // A driver that comes back at once from a wait for an image, as on a player's Intel Arc.
        if (!unseen_alone) test_lost_images("image_late=0,one_queue,wait_early", true, false, away_s);
      }
    }
    // The way before, whose word is lost: a card that stands for good, and with NVIDIA's driver a process too (Way).
    if (signals_alone) test_lost_signals(false), test_lost_signals(true);
  }
  std::printf("%llu checks, %d failed\n", (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
