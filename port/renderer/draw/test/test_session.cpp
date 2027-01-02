// The test of the session (src/session.h, task T-0041) on the GPU: frames of ClearF and Resolve plans through
// HostSession into the registry's textures, read back with read_resolved and compared with the color cleared; draws
// with no EDRAM mode counted as such; every frame submitted. Odd seeds run with a small prepared set, written into the
// build folder; even seeds with no set file, as the program does.
//
// For the present (task T-0220): the front buffer's view after a resolve, copied texel by texel into an image of the
// test in the frame's command buffer, equals what read_resolved read; every frame is submitted with a binary semaphore
// to wait for (the frame before's) and one to signal, and a frame with nothing recorded still submits its wait. On
// Windows, a session on a hidden window (never shown) presents its front buffer into a swap chain made on the
// session's device, with the swap chain image's semaphores in the frame's submit, and the image read back equals the
// front buffer.
//
// Also: the light of the particles comes out in the order of the memory's bytes, at three render scales (test_light_order).
// A draw with an infinite or a huge constant or texture never goes the short way of small numbers (test_small_numbers).
//
//   test_session --seed N --frames N --set <scratch file> [--device N]
#define XXH_INLINE_ALL  // the header alone, no library to link
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "../../device/src/state.h"
#include "../../backend/pool.h"
#include "../../shaders/keys.h"
#include "../../shaders/shader_store.h"
#include "../../shaders/stored_pipeline.h"
#include "../src/session.h"
#include "../src/find_changes.h"
#include "../src/tape.h"

using namespace bf::render;
using namespace bf::render::draw;

namespace {

int g_failures = 0;
uint64_t g_checks = 0;
constexpr uint64_t kTimeout = 5000000000ull;  // 5 s

bool check(bool ok, uint32_t frame, const char* what) {
  ++g_checks;
  if (!ok && g_failures++ < 20) std::printf("FAIL frame %u: %s\n", frame, what);
  return ok;
}

void image_barrier(const backend::Device& device, VkCommandBuffer cmd, VkImage image, VkImageLayout from,
                   VkImageLayout to, VkPipelineStageFlags src_stages, VkAccessFlags src_access,
                   VkPipelineStageFlags dst_stages, VkAccessFlags dst_access) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = src_access;
  b.dstAccessMask = dst_access;
  b.oldLayout = from;
  b.newLayout = to;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = image;
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  device.fn.vkCmdPipelineBarrier(cmd, src_stages, dst_stages, 0, 0, nullptr, 0, nullptr, 1, &b);
}

// Records the copy of `front`'s view texel by texel into an image, then of the image into `back`, ready for the host
// once the frame's submit has run. The image is a swap chain image when `given` is set (it then ends in
// PRESENT_SRC_KHR), else one made here into `image` and `view` (it ends in TRANSFER_SRC_OPTIMAL).
bool record_view_copy(HostSession& session, Blitter& blitter, VkCommandBuffer cmd,
                      const HostSession::FrontBuffer& front, VkImage given, VkImageView given_view, VkFormat format,
                      backend::Image& image, VkImageView& view, backend::Buffer& back) {
  backend::Device& device = session.device();
  VkImage target = given;
  VkImageView target_view = given_view;
  if (!given) {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = {front.width, front.height, 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (!session.allocator().make_image(info, backend::MemoryUse::kDevice, image)) return false;
    VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    v.image = image.handle;
    v.viewType = VK_IMAGE_VIEW_TYPE_2D;
    v.format = format;
    v.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (device.fn.vkCreateImageView(device.handle, &v, nullptr, &view) != VK_SUCCESS) return false;
    target = image.handle;
    target_view = view;
  }
  if (!session.allocator().make_buffer(VkDeviceSize(front.width) * front.height * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                       backend::MemoryUse::kReadback, back)) {
    return false;
  }
  image_barrier(device, cmd, target, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
  const BlitRect rect{0, 0, front.width, front.height};
  BlitTarget to;
  to.view = target_view;
  to.format = format;
  to.width = front.width;
  to.height = front.height;
  if (!blitter.copy(cmd, BlitSource::kColor, front.view, VK_NULL_HANDLE, rect, to, rect)) return false;
  image_barrier(device, cmd, target, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = {front.width, front.height, 1};
  device.fn.vkCmdCopyImageToBuffer(cmd, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back.handle, 1, &region);
  VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  device.fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0,
                                 nullptr, 0, nullptr);
  if (given) {
    image_barrier(device, cmd, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, 0, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0);
  }
  return true;
}

void release_view_copy(HostSession& session, backend::Image& image, VkImageView& view, backend::Buffer& back) {
  backend::Device& device = session.device();
  if (view) device.fn.vkDestroyImageView(device.handle, view, nullptr);
  view = VK_NULL_HANDLE;
  if (image.handle) session.allocator().destroy(image);
  if (back.handle) session.allocator().destroy(back);
}

// The bytes of an RGBA8 or BGRA8 texel of the color cleared.
void texel_of(const float (&color)[4], VkFormat format, uint8_t (&out)[4]) {
  for (int k = 0; k < 4; ++k) out[k] = uint8_t(std::lround(color[k] * 255.0f));
  if (format == VK_FORMAT_B8G8R8A8_UNORM) std::swap(out[0], out[2]);
}

// A frame's clear of color target 0, a surface of the size given.
void clear_target(HostSession& session, uint32_t object, uint32_t width, uint32_t height, uint32_t base,
                  const float (&color)[4], uint32_t frame, GuestSurface (&surfaces)[5]) {
  for (GuestSurface& surface : surfaces) surface = GuestSurface();
  surfaces[0] = read_surface(object, false, width, base, (width - 1) << 18 | (height - 1) << 3);
  ClearPlan clear;
  for (int k = 0; k < 4; ++k) clear.color[k] = color[k];
  ClearOp whole;
  whole.target = 0;
  whole.color = true;
  whole.rect = {0, 0, int32_t(width), int32_t(height)};
  clear.ops.push_back(whole);
  const ClearCounts cleared = session.clear(clear, surfaces);
  check(cleared.cleared == 1, frame, "the clear clears one target");
}

// Its resolve into a k_8_8_8_8 texture of the surface's size at `address`, the whole surface.
void resolve_target(HostSession& session, uint32_t width, uint32_t height, uint32_t address, uint32_t frame,
                    const GuestSurface (&surfaces)[5]) {
  HostResolveCall resolve;
  resolve.has_texture = true;
  resolve.fetch[1] = address | 6u;
  resolve.fetch[2] = (width - 1) | (height - 1) << 13;
  resolve.fetch[5] = 1u << 9;
  resolve.dest_info = 6u << 7;
  const ResolvePlan plan;  // no fault, a converting copy from color target 0
  const HostResolveCounts copied = session.resolve(plan, resolve, surfaces);
  check(copied.copies + copied.given == 1, frame, "the resolve copies once or gives its picture");
}

#if defined(_WIN32)
// A window of the platform that is never shown: no WS_VISIBLE and no ShowWindow.
struct HiddenWindow {
  HWND hwnd = nullptr;
  backend::Window handle;
  bool create(uint32_t width, uint32_t height) {
    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = instance;
    wc.lpszClassName = L"bf_session_test";
    RegisterClassW(&wc);
    RECT r{0, 0, LONG(width), LONG(height)};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    hwnd = CreateWindowExW(WS_EX_NOACTIVATE, wc.lpszClassName, L"bf session test", WS_OVERLAPPEDWINDOW, 0, 0,
                           r.right - r.left, r.bottom - r.top, nullptr, nullptr, instance, nullptr);
    if (!hwnd) return false;
    handle.kind = backend::WindowKind::kWin32;
    handle.display = instance;
    handle.window = hwnd;
    return true;
  }
  ~HiddenWindow() {
    if (hwnd) DestroyWindow(hwnd);
  }
};
#endif

// The session on a hidden window: its surface, a swap chain on its device, and frames whose front buffer is copied
// into the swap chain image and presented, the image's semaphores in the frame's submit.
void test_window(const char* set_path, int32_t index, uint32_t seed, uint32_t frames) {
#if defined(_WIN32)
  constexpr uint32_t kWidth = 160, kHeight = 96;
  HiddenWindow window;
  if (!window.create(kWidth, kHeight)) {
    std::printf("window: no hidden window could be made (skipped)\n");
    return;
  }
  std::vector<uint8_t> memory(size_t(64) << 20);
  SessionConfig config;
  config.set_path = set_path;
  config.device_index = index;
  config.validation = true;
  config.window = window.handle;
  std::string error;
  HostSession session;
  if (!check(session.create(config, {memory.data(), memory.size()}, &error), 0, "the session on a window")) {
    std::printf("   %s\n", error.c_str());
    return;
  }
  check(session.surface() != nullptr, 0, "the session has the window's surface");
  check(session.device().features.swapchain, 0, "the session's device has the swap chain extension");
  backend::Swapchain chain;
  backend::SwapchainConfig sc;
  sc.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;  // the test reads the image back
  if (!check(chain.create(session.device(), *session.surface(), sc, kWidth, kHeight, &error), 0, "the swap chain")) {
    std::printf("   %s\n", error.c_str());
    return;
  }
  Blitter blitter;
  check(blitter.create(session.device(), session.device().graphics, &error), 0, "the test's blitter");
  std::mt19937 rng(seed * 7919u + 1);
  const uint32_t width = chain.extent.width, height = chain.extent.height;
  const uint32_t address = 0x1E000000u;
  uint64_t presented = 0, compared = 0;
  for (uint32_t frame = 0; frame < frames; ++frame) {
    float color[4];
    for (int k = 0; k < 4; ++k) color[k] = float(rng() % 256) / 255.0f;
    GuestSurface surfaces[5];
    clear_target(session, 0x2000, width, height, 0, color, frame, surfaces);
    resolve_target(session, width, height, address, frame, surfaces);

    HostSession::FrontBuffer front;
    if (!check(session.front_buffer(address, front), frame, "the window's front buffer")) break;
    check(front.width == width && front.height == height, frame, "the window's front buffer has the window's size");
    backend::Swapchain::Frame image;
    const backend::Swapchain::Status got = chain.acquire(image, 2000000000ull);
    if (!check(got == backend::Swapchain::Status::kOk || got == backend::Swapchain::Status::kSuboptimal, frame,
               "an image of the swap chain")) {
      break;
    }
    VkCommandBuffer cmd = session.frame_commands();
    backend::Image unused;
    VkImageView unused_view = VK_NULL_HANDLE;
    backend::Buffer back;
    const bool recorded = check(cmd != VK_NULL_HANDLE && record_view_copy(session, blitter, cmd, front, image.image,
                                                                          image.view, chain.format, unused,
                                                                          unused_view, back),
                                frame, "the present recorded into the frame's command buffer");
    // The copy into the image waits for its acquire; present waits for the frame's submit.
    backend::Queue::Wait wait;
    wait.semaphore = image.acquired;
    wait.stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    const uint64_t point = session.end_frame(&wait, 1, &image.ready, 1);
    blitter.close(point);
    check(point != 0, frame, "the window's frame submits with the image's semaphores");
    const backend::Swapchain::Status shown = chain.present(image, point);
    presented += check(shown == backend::Swapchain::Status::kOk || shown == backend::Swapchain::Status::kSuboptimal,
                       frame, "the frame is presented");
    if (point && !session.device().graphics.wait(point, kTimeout)) {
      std::printf("FAIL frame %u: the window's frame did not pass (its wait was never signalled)\n", frame);
      std::_Exit(1);
    }
    if (recorded && point) {
      session.allocator().invalidate(back.memory);
      uint8_t want[4];
      texel_of(color, chain.format, want);
      uint32_t bad = 0;
      for (VkDeviceSize i = 0; i + 4 <= back.size; i += 4) bad += std::memcmp(back.data() + i, want, 4) != 0;
      check(bad == 0, frame, "the swap chain image read back is the front buffer");
      ++compared;
    }
    release_view_copy(session, unused, unused_view, back);
  }
  session.device().wait_idle();
  blitter.destroy();
  const VkFormat format = chain.format;
  chain.destroy();
  check(session.device().instance->errors.load() == 0, frames, "no error from the layer or the driver (window)");
  check(session.stats().failed_submits == 0, frames, "no submit failed (window)");
  session.destroy();
  std::printf("window: %ux%u, format %d, %llu frames presented, %llu images compared\n", width, height, int(format),
              (unsigned long long)presented, (unsigned long long)compared);
#else
  (void)set_path, (void)index, (void)seed, (void)frames;
  std::printf("window: no hidden window on this platform here (skipped)\n");
#endif
}

}  // namespace

void set_environment(const char* name, const char* value) {
#ifdef _WIN32
  _putenv_s(name, value);
#else
  if (*value) setenv(name, value, 1);
  else unsetenv(name);
#endif
}

// Task T-0245: a session with compile workers (N16, N17) whose device BF_TEST_DEVICE_LOST marks lost at once (N01):
// its submits fail, its waits end, and destroy still frees everything.
void test_lost(const char* set_path, int32_t index, std::vector<uint8_t>& memory) {
  set_environment("BF_TEST_DEVICE_LOST", "0");
  SessionConfig config;
  config.set_path = set_path;
  config.device_index = index;
  config.compile_workers = true;
  HostSession session;
  std::string error;
  const bool made = session.create(config, {memory.data(), memory.size()}, &error);
  set_environment("BF_TEST_DEVICE_LOST", "");
  if (!check(made, 0, "a session with compile workers")) {
    std::printf("   %s\n", error.c_str());
    return;
  }
  check(!session.lost(), 0, "not lost before a submit");
  check(session.frame_commands() != VK_NULL_HANDLE, 0, "a command buffer");
  check(session.end_frame() == 0, 0, "a submit of a lost device fails");
  check(session.lost() && session.stats().failed_submits == 1, 0, "BF_TEST_DEVICE_LOST marks the device lost");
  check(!session.device().graphics.wait(uint64_t(1) << 62), 0, "a wait on a lost device ends at once, failed");
  session.destroy();
  check(!session.created(), 0, "a lost session is destroyed");
}

// Task T-0223: NativeXRenderer's shadow maps (D92) through the session. The scale is taken only above the render scale
// (1 here: the set has none); a depth surface not of the output's size gets a shadow map's target when a draw or a
// clear of depth binds it with no color surface (a draw marks it at its first check, before any refusal), a resolve
// from it then copies into a texture at the shadow scale, a draw with a color surface takes the render scale's target,
// and the output's size is never a shadow map.
void test_shadow_maps(const char* set_path, int32_t index, std::vector<uint8_t>& memory, uint32_t seed) {
  std::string error;
  SessionConfig config;
  config.set_path = set_path;
  config.device_index = index;
  config.output_width = 160, config.output_height = 96;
  {
    HostSession low;
    if (!check(low.create(config, {memory.data(), memory.size()}, &error), 0, "the shadow maps' session")) return;
    check(low.set_shadow_scale(0.5) == 0.0f && low.shadow_scale() == 0.0f && !low.targets().shadow_scaled(), 0,
          "a shadow scale under the render scale is not taken");
    check(low.set_shadow_scale(1.0) == 0.0f, 0, "a shadow scale equal to the render scale is not taken");
  }
  HostSession session;
  if (!check(session.create(config, {memory.data(), memory.size()}, &error), 0, "the shadow maps' session")) return;
  const float scale = 2.0f + float(seed % 3);
  check(session.set_shadow_scale(scale) == scale && session.shadow_scale() == scale, 0, "the shadow scale is taken");
  std::mt19937 rng(seed * 7 + 1);
  bf::device::State state;  // no EDRAM mode: a draw stops at its first check
  uint32_t maps = 0;
  for (uint32_t frame = 0; frame < 6; ++frame) {
    const uint32_t width = 8 + rng() % 120, height = 8 + rng() % 120;
    const bool output = frame == 5;  // the output's size: never a shadow map
    const uint32_t w = output ? 160 : width, h = output ? 96 : height;
    const uint32_t object = 0x2000 + 0x100 * frame, base = rng() % 64;
    GuestSurface surfaces[5];
    surfaces[4] = read_surface(object, true, w, base, (w - 1) << 18 | (h - 1) << 3);
    const GuestSurface depth = surfaces[4];
    const bool by_draw = frame % 2 == 0;
    if (by_draw) {
      DrawCall call;
      call.state = &state;
      call.frame = frame;
      for (uint32_t i = 0; i < 5; ++i) call.surfaces[i] = surfaces[i];
      // With a color surface bound first: no mark.
      call.surfaces[0] = read_surface(object + 0x40, false, w, base + 1, (w - 1) << 18 | (h - 1) << 3);
      check(session.draw(call) == DrawResult::kEdramMode, frame, "a draw with no EDRAM mode");
      check(!session.targets().is_shadow(depth), frame, "a draw with a color surface marks no shadow map");
      call.surfaces[0] = GuestSurface();
      check(session.draw(call) == DrawResult::kEdramMode, frame, "a draw with no EDRAM mode");
    } else {
      ClearPlan clear;
      clear.z = 1.0f;
      ClearOp op;
      op.depth = op.stencil = true;
      op.rect = {0, 0, int32_t(w), int32_t(h)};
      clear.ops.push_back(op);
      check(session.clear(clear, surfaces).cleared == 1, frame, "the depth clear clears one target");
    }
    check(session.targets().is_shadow(depth) == !output, frame,
          output ? "the output's size is no shadow map" : "the depth surface bound alone is a shadow map");
    maps += session.targets().is_shadow(depth);
    if (output) continue;
    // A resolve of the depth surface's words into a k_8_8_8_8 texture of its size.
    HostResolveCall resolve;
    resolve.has_texture = true;
    const uint32_t address = 0x1E000000u + 0x40000u * frame;
    resolve.fetch[1] = address | 6u;
    resolve.fetch[2] = (w - 1) | (h - 1) << 13;
    resolve.fetch[5] = 1u << 9;
    resolve.dest_info = 6u << 7;
    ResolvePlan plan;
    plan.source = 4;
    plan.copy = ResolveCopy::kRaw;
    session.resolve(plan, resolve, surfaces);
    ResolvedTexture* texture = session.resolved().find_newest(address);
    if (check(texture != nullptr, frame, "the depth resolve made a texture")) {
      check(texture->shadow && texture->scale.x == scale && texture->width == RenderScale{scale, scale}.host_width(w) &&
                texture->height == RenderScale{scale, scale}.host_height(h),
            frame, "the shadow map's resolve is kept at the shadow scale");
    }
    session.end_frame();
  }
  check(maps == 5 && session.targets().shadow_maps() == 5, 6, "five shadow maps marked");
  check(session.stats().failed_submits == 0, 6, "no submit failed");
  std::printf("shadow maps: scale %.0f, %u marked\n", double(scale), maps);
}

// The shadow maps as the game makes them, three in a frame: the one depth surface is cleared, drawn into (here cleared
// in a part) and resolved into a slice of one texture. The texture must have what was drawn, whether it takes the
// pictures of the target itself (src/given.h) or copies of them (BF_RENDER_GIVE=0).
void test_given_maps(const char* set_path, int32_t index, std::vector<uint8_t>& memory, uint32_t seed) {
  constexpr uint32_t kFrames = 40, kSlices = 3;
  for (const bool give : {true, false}) {
    SessionConfig config;
    config.set_path = set_path;
    config.device_index = index;
    config.output_width = 160, config.output_height = 96;
    HostSession session;
    std::string error;
    set_environment("BF_RENDER_GIVE", give ? "" : "0");
    const bool made = session.create(config, {memory.data(), memory.size()}, &error);
    set_environment("BF_RENDER_GIVE", "");
    if (!check(made, 0, "a session for the pictures of the shadow maps")) return;
    check(session.given().on() == give, 0, "BF_RENDER_GIVE says whether a target gives its picture");
    std::mt19937 rng(seed * 11 + 5);
    const uint32_t w = 16 + rng() % 100, h = 16 + rng() % 70, address = 0x1D000000u;
    GuestSurface surfaces[5];
    surfaces[4] = read_surface(0x4000, true, w, rng() % 64, (w - 1) << 18 | (h - 1) << 3);
    struct Map {
      float z = 0.0f, part_z = 0.0f;
      ClearRect part;
    } maps[kSlices];
    const auto clear = [&](float z, const ClearRect& rect, bool stencil) {
      ClearPlan plan;
      plan.z = z;
      ClearOp op;
      op.depth = true, op.stencil = stencil;
      op.rect = rect;
      plan.ops.push_back(op);
      return session.clear(plan, surfaces).cleared == 1;
    };
    uint32_t bad = 0, read = 0;
    for (uint32_t frame = 0; frame < kFrames; ++frame) {
      for (uint32_t slice = 0; slice < kSlices; ++slice) {
        Map& m = maps[slice];
        m.z = float(rng() % 1000) / 999.0f, m.part_z = float(rng() % 1000) / 999.0f;
        m.part = {int32_t(rng() % w), int32_t(rng() % h), 0, 0};
        m.part.x2 = m.part.x1 + 1 + int32_t(rng() % w), m.part.y2 = m.part.y1 + 1 + int32_t(rng() % h);
        check(clear(m.z, {0, 0, int32_t(w), int32_t(h)}, true) && clear(m.part_z, m.part, false), frame,
              "a shadow map is cleared and drawn into");
        HostResolveCall resolve;
        resolve.flags = 4;
        resolve.has_texture = true;
        resolve.slice = slice;
        resolve.fetch[1] = address | 22u;
        resolve.fetch[2] = (w - 1) | (h - 1) << 13 | (kSlices - 1) << 26;
        resolve.fetch[5] = 1u << 9;
        ResolvePlan plan;
        plan.source = 4;
        plan.copy = ResolveCopy::kRaw;
        session.resolve(plan, resolve, surfaces);
      }
      for (uint32_t slice = 0; frame % 7 == 6 && slice < kSlices; ++slice) {
        HostSession::Picture picture;
        if (!check(session.read_resolved(address, picture, slice) && picture.width == w && picture.height == h, frame,
                   "a shadow map is read back")) {
          continue;
        }
        const Map& m = maps[slice];
        for (uint32_t i = 0; i < w * h; ++i) {
          const int32_t x = int32_t(i % w), y = int32_t(i / w);
          const bool part = x >= m.part.x1 && x < m.part.x2 && y >= m.part.y1 && y < m.part.y2;
          float z = 0.0f;
          std::memcpy(&z, &picture.texels[size_t(i) * 4], 4);
          bad += std::fabs(z - (part ? m.part_z : m.z)) > 2e-7f;
        }
        ++read;
      }
      session.end_frame();
      // Whether the card has room is asked by a thread of its own (card_room.h). In play its answer is there by the next frame, here a frame is over sooner.
      const uint64_t question = session.device().ask_memory();
      for (backend::CardMemory said; !session.device().memory_said(question, said);) std::this_thread::yield();
    }
    const HostSession::Stats& s = session.stats();
    check(!bad && read, kFrames, "every texel of the shadow maps is what was drawn");
    check(s.resolves_given + s.resolve_copies == kFrames * kSlices, kFrames, "each resolve was given or copied");
    check(give ? s.resolve_copies <= 4 * kSlices : !s.resolves_given, kFrames,
          "the pictures are given once the frames are known, and never without that");
    check(s.failed_submits == 0, kFrames, "no submit failed");
    std::printf("shadow maps %ux%u: %llu resolves gave the target's picture, %llu were copied\n", w, h,
                (unsigned long long)s.resolves_given, (unsigned long long)s.resolve_copies);
  }
}

// The render scale with x and y apart (a picture that is not as wide as the game's): in the shaders' configuration, in a
// set made with it, in the targets and in the textures resolved from them. The shadow maps' scale is one for both axes
// and must be above the larger of the two.
void test_scale_per_axis(const char* set_path, int32_t index, std::vector<uint8_t>& memory) {
  std::string error;
  const std::string path = (std::filesystem::path(set_path).parent_path() / "apart.bfps").string();
  const uint32_t width = 160, height = 96;
  for (int way = 0; way < 4; ++way) {  // both given, from a set made with them, one given, one given with the other 0.5
    SessionConfig config;
    config.device_index = index;
    config.output_width = width, config.output_height = height;
    if (way == 1) {
      config.set_path = path;
    } else {
      config.scale = 2.0f;
      config.scale_y = way == 0 ? 1.5f : way == 3 ? 0.5f : 0.0f;
    }
    const float wanted_y = way == 2 ? 2.0f : way == 3 ? 0.5f : 1.5f;
    HostSession session;
    if (!check(session.create(config, {memory.data(), memory.size()}, &error), way, "a session with two scales")) return;
    const RenderScale scale = session.render_scale();
    check(session.scale() == 2.0f && scale.x == 2.0f && scale.y == wanted_y, way, "the scale on each axis");
    if (way == 0) {
      bf_shaders::PreparedSet set;
      set.SetConfig(session.maker().config_text(), session.maker().config_hash());
      if (!check(set.Write(path, &error), way, "a set with two scales")) return;
    }
    bf_shaders::TranslatorConfig shaders;
    check(bf_shaders::ParseConfig(session.maker().config_text(), shaders, &error) && shaders.scale_x == 2.0f &&
              shaders.scale_y == wanted_y,
          way, "the shaders have the scale of each axis");
    const float color[4] = {0.25f, 0.5f, 0.75f, 1.0f};
    GuestSurface surfaces[5];
    clear_target(session, 0x3000, width, height, 0, color, uint32_t(way), surfaces);
    const Target* target = session.targets().get(surfaces[0]);
    check(target && target->scale.x == 2.0f && target->scale.y == wanted_y && target->width == uint32_t(2 * width) &&
              target->height == uint32_t(float(height) * wanted_y),
          way, "the target's pixels on each axis");
    const uint32_t address = 0x1C000000u;
    resolve_target(session, width, height, address, uint32_t(way), surfaces);
    const ResolvedTexture* texture = session.resolved().find_newest(address);
    check(texture && texture->scale.x == 2.0f && texture->scale.y == wanted_y &&
              texture->width == uint32_t(2 * width) && texture->height == uint32_t(float(height) * wanted_y),
          way, "the resolved texture's pixels on each axis");
    check(session.set_shadow_scale(1.8) == 0.0f, way, "a shadow scale between the two is not taken");
    check(session.set_shadow_scale(3.0) == 3.0f, way, "a shadow scale above both is taken");
    session.end_frame();
    check(session.stats().failed_submits == 0, way, "no submit failed");
  }
}

// The light of the particles (vertex_resolves.h, "The light of the frame before"): drawn as a picture of 256 x 32 texels,
// resolved tiled, and read by the next frame's light pass as texels in the order of the memory's bytes. At any render scale
// each texel must come out at the place in memory where the vertex shaders read it.
void test_light_order(int32_t index, std::vector<uint8_t>& memory, uint32_t seed) {
  std::mt19937 rng(seed);
  uint32_t step = 0;
  for (const float scale : {0.5f, 4.0f / 3.0f, 2.0f}) {
    std::string error;
    SessionConfig config;
    config.device_index = index;
    config.scale = scale;
    HostSession session;
    if (!check(session.create(config, {memory.data(), memory.size()}, &error), step, "a session for the light")) return;
    GuestSurface surfaces[5];
    surfaces[0] = read_surface(0x4000, false, 256, 7u << 16, 255u << 18 | 31u << 3);
    std::vector<uint8_t> wanted(256 * 32 * 4, 255);
    const auto put = [&](const ClearRect& rect, const std::array<uint8_t, 4>& texel) {
      ClearPlan clear;
      for (int k = 0; k < 4; ++k) clear.color[k] = float(texel[k]) / 255.0f;
      ClearOp op;
      op.target = 0, op.color = true, op.rect = rect;
      clear.ops.push_back(op);
      check(session.clear(clear, surfaces).cleared == 1, step, "a clear of the light");
    };
    put({0, 0, 256, 32}, {255, 255, 255, 255});
    for (int i = 0; i < 300; ++i) {  // particles with a light of their own
      const uint32_t x = uint32_t(rng() % 256), y = uint32_t(rng() % 32);
      const std::array<uint8_t, 4> texel = {uint8_t(x), uint8_t(y), uint8_t(rng() % 256), 255};
      put({int32_t(x), int32_t(y), int32_t(x + 1), int32_t(y + 1)}, texel);
      std::memcpy(&wanted[size_t(tiled_offset_2d(int32_t(x), int32_t(y), 256, 4)) / 4], texel.data(), 4);
    }
    const uint32_t address = 0x01000000;
    HostResolveCall resolve;
    resolve.has_texture = true;
    resolve.fetch[0] = 2u | 8u << 22 | 1u << 31;  // 256 texels a row, tiled
    resolve.fetch[1] = address | 38u;
    resolve.fetch[2] = 255u | 31u << 13;
    resolve.fetch[5] = 1u << 9;
    resolve.dest_info = 38u << 7;
    ResolvePlan plan;
    plan.address = address;
    check(session.resolve(plan, resolve, surfaces).copies == 1, step, "the light's resolve copies once");
    ResolvedTexture* const light = session.resolved().find_newest(address);
    if (!check(light && light->data && light->width == 256 && light->height == 32, step,
               "the light keeps the guest's size at any scale")) {
      return;
    }
    uint32_t in_rows[6];
    std::memcpy(in_rows, resolve.fetch, sizeof(in_rows));
    in_rows[0] &= ~(1u << 31);
    check(&as_read(*light, in_rows) == light && !light->rows, step, "a resolve that no vertices read has no rows");
    light->vertex_data = true;  // a draw read it as vertices (note_ranges)
    check(session.resolve(plan, resolve, surfaces).copies == 1, step, "the next resolve copies too");
    ResolvedTexture& read = as_read(*light, in_rows);
    ViewKind kind = ViewKind::kPlaceholder;
    check(session.stats().row_writes == 1 && &read != light, step, "a fetch in rows gets the rows");
    check(session.views().view(0, in_rows, ViewDimension::k2DArray, false, 0, &kind) == read.view() &&
              kind == ViewKind::kResolved && !session.views().is_resolved(in_rows),
          step, "a draw samples them, by their own size");
    check(&as_read(*light, resolve.fetch) == light, step, "a tiled fetch gets the picture");

    Blitter blitter;
    check(blitter.create(session.device(), session.device().graphics, &error), step, "the test's blitter");
    HostSession::FrontBuffer front;
    front.view = read.slice0, front.width = read.width, front.height = read.height;
    backend::Image image;
    VkImageView view = VK_NULL_HANDLE;
    backend::Buffer back;
    VkCommandBuffer cmd = session.frame_commands();
    resolved_use(cmd, session.device(), read, false, TargetUse::kSampled);
    const bool recorded = check(record_view_copy(session, blitter, cmd, front, VK_NULL_HANDLE, VK_NULL_HANDLE,
                                                 VK_FORMAT_R8G8B8A8_UNORM, image, view, back), step, "the copy of the rows");
    const uint64_t point = session.end_frame();
    blitter.close(point);
    if (check(point && session.device().graphics.wait(point), step, "the light's frame runs") && recorded) {
      session.allocator().invalidate(back.memory);
      check(std::memcmp(back.data(), wanted.data(), wanted.size()) == 0, step, "each light at its place in memory");
    }
    release_view_copy(session, image, view, back);
    blitter.destroy();
    ++step;
  }
}

// Whose own multiply gives 0 for a factor of 0 takes the shaders that leave it to the card: a driver of AMD's cards that
// has a rule for each float operation. Every other card, and an AMD card without that, tests the factors itself, and names
// the tests that a draw of small numbers can do without.
void test_products(int32_t index, std::vector<uint8_t>& memory) {
  struct Case {
    const char* card;
    const char* products;  // BF_RENDER_PRODUCTS
    int way;               // ZeroProducts, or -1: 1 where this PC's driver has what it needs, else 3
  };
  const Case cases[] = {{"driver=3", "", -1},       {"driver=1", "", -1},      {"driver=2", "", -1},
                        {"driver=4", "", 3},        {"driver=6", "", 3},       {"driver=3,no_options", "", 3},
                        {"driver=3,api=1.1", "", 3}, {"driver=3", "tested", 0}, {"driver=4", "native", -1},
                        {"driver=4", "minus", 2}};
  const char* card = std::getenv("BF_RENDER_CARD");
  const std::string card_before = card ? card : "";
  uint32_t step = 0;
  for (const Case& c : cases) {
    set_environment("BF_RENDER_CARD", c.card);
    set_environment("BF_RENDER_PRODUCTS", c.products);
    SessionConfig config;
    config.device_index = index;
    HostSession session;
    std::string error;
    const bool made = session.create(config, {memory.data(), memory.size()}, &error);
    set_environment("BF_RENDER_CARD", card_before.c_str());
    set_environment("BF_RENDER_PRODUCTS", "");
    if (!check(made, step, "a session for the products")) {
      std::printf("   as \"%s\": %s\n", c.card, error.c_str());
      return;
    }
    const backend::Features& has = session.device().features;
    const bool can = has.float_controls_2 && has.float_preserve_32;
    const int way = c.way >= 0 ? c.way : can ? 1 : c.products[0] ? 0 : 3;
    bf_shaders::TranslatorConfig shaders;
    if (!check(bf_shaders::ParseConfig(session.maker().config_text(), shaders, &error) &&
                   int(shaders.zero_products) == way,
               step, "how the shaders make 0 of a product with 0"))
      std::printf("   as \"%s\" with \"%s\": %d, wanted %d\n", c.card, c.products, int(shaders.zero_products), way);
    ++step;
  }
}

// Every card takes the slopes of a texture's place by itself, unless a test asks for the shader's.
void test_own_slopes(int32_t index, std::vector<uint8_t>& memory) {
  uint32_t step = 0;
  for (const char* way : {"", "0"}) {
    set_environment("BF_RENDER_OWN_SLOPES", way);
    SessionConfig config;
    config.device_index = index;
    HostSession session;
    std::string error;
    const bool made = session.create(config, {memory.data(), memory.size()}, &error);
    set_environment("BF_RENDER_OWN_SLOPES", "");
    if (!check(made, step, "a session for the slopes")) {
      std::printf("   %s\n", error.c_str());
      return;
    }
    bf_shaders::TranslatorConfig shaders;
    check(bf_shaders::ParseConfig(session.maker().config_text(), shaders, &error) && shaders.own_slopes == !*way, step++,
          "whose slopes a read of a texture has");
  }
}

// The shaders take the shorter ways, and a draw sends the words that they ask for, unless a test asks for the long ones.
void test_short_ways(int32_t index, std::vector<uint8_t>& memory) {
  uint32_t step = 0;
  for (const char* way : {"", "0"}) {
    set_environment("BF_RENDER_SHORT_WAYS", way);
    SessionConfig config;
    config.device_index = index;
    HostSession session;
    std::string error;
    const bool made = session.create(config, {memory.data(), memory.size()}, &error);
    set_environment("BF_RENDER_SHORT_WAYS", "");
    if (!check(made, step, "a session for the shorter ways")) {
      std::printf("   %s\n", error.c_str());
      return;
    }
    bf_shaders::TranslatorConfig shaders;
    check(bf_shaders::ParseConfig(session.maker().config_text(), shaders, &error) && shaders.short_ways == !*way &&
              session.samplers().ready_offsets == !*way,
          step++, "the shaders and the words sent to them belong together");
  }
}

// The ground's shaders ask for a square's tile to the texel, unless a test wants the card's own rounding.
void test_exact_tiles(int32_t index, std::vector<uint8_t>& memory) {
  uint32_t step = 0;
  for (const char* way : {"", "0"}) {
    set_environment("BF_RENDER_EXACT_TILES", way);
    SessionConfig config;
    config.device_index = index;
    HostSession session;
    std::string error;
    const bool made = session.create(config, {memory.data(), memory.size()}, &error);
    set_environment("BF_RENDER_EXACT_TILES", "");
    if (!check(made, step, "a session for the ground's tiles")) {
      std::printf("   %s\n", error.c_str());
      return;
    }
    bf_shaders::TranslatorConfig shaders;
    check(bf_shaders::ParseConfig(session.maker().config_text(), shaders, &error) && shaders.exact_tiles == !*way, step++,
          "the shaders ask for a tile as the switch says");
  }
}

// What the two tests of small numbers draw: a triangle over the whole target, through one of two pixel shaders,
//   r0 = c0 * c1 (or a texture's color * c0), r1 = r0 * c3, color = r1 * c4 + c2.
// A third one compares the texture with c0 as the game's shaders do it with the sun's shadow map.
// The textures are of one number each: 1 in 8 bits, the same times 32 and times 64, and 1 and infinity as half floats.
struct NumberDraws {
  static constexpr uint32_t kCells = 16, kCell = 4, kSize = kCells * kCell, kPictures = 0x02000000;
  struct Picture {
    uint32_t format, exponent;
    uint8_t bytes[2];
    bool small;
  };
  static constexpr Picture pictures[] = {{6, 0, {0xFF, 0xFF}, true},
                                         {6, 5, {0xFF, 0xFF}, true},
                                         {6, 6, {0xFF, 0xFF}, false},
                                         {32, 0, {0x3C, 0x00}, false},
                                         {32, 0, {0x7C, 0x00}, false}};
  bf::device::State s;
  DrawCall call;
  uint64_t hashes[3] = {};

  static std::vector<uint8_t> guest(std::initializer_list<uint32_t> words) {
    std::vector<uint8_t> out;
    for (uint32_t w : words) {
      for (int shift = 24; shift >= 0; shift -= 8) out.push_back(uint8_t(w >> shift));
    }
    return out;
  }
  void put(uint32_t stage, uint32_t constant, uint32_t component, float value) {
    const uint32_t at = stage * bf::device::kShaderConstants + constant;
    s.sent.constants[4 * at + component] = std::bit_cast<uint32_t>(value);
  }
  void picture(uint32_t which) {
    const Picture& p = pictures[which];
    const uint32_t fetch[6] = {2u | 2u << 10 | 2u << 13 | 1u << 22, (kPictures + 0x1000 * which) | p.format | 1u << 6,
                               3u | 3u << 13, 0x688u << 1 | p.exponent << 13 | 2u << 23, 0, 1u << 9};
    std::memcpy(&s.sent.fetch[0], fetch, sizeof(fetch));
  }
  bool begin(HostSession& session, std::vector<uint8_t>& memory) {
    // a0 = the vertex's number, position = c[a0].
    const std::vector<uint8_t> vertex = guest({0x00002001, 0x00002000, 0, 0x5C000000, 0x0000006C, 0x22000000,  //
                                               0xC80F803E, 0xE0000000, 0x02000000});
    const std::vector<uint8_t> pixels[3] = {
        guest({0x00003001, 0x00002000, 0, 0xC80F0000, 0, 0x01000100, 0xC80F0001, 0, 0x81000300,  //
               0xC80F8000, 0, 0x8B010402}),
        guest({0x00014001, 0x00002000, 0, 0x90000001, 0x1FFFF688, 0x00004000, 0xC80F0000, 0, 0x81000000,  //
               0xC80F0001, 0, 0x81000300, 0xC80F8000, 0, 0x8B010402}),
        guest({0x00014001, 0x00002000, 0, 0x90000001, 0x1FFF0688, 0x00014000, 0xC80F0000, 0, 0x86000000,  //
               0xC80F0001, 0, 0x81000300, 0xC80F8000, 0, 0x8B010402})};
    for (uint32_t p = 0; p < std::size(pictures); ++p) {
      for (uint32_t i = 0; i < 0x1000; ++i) memory[kPictures + 0x1000 * p + i] = pictures[p].bytes[i & 1];
    }
    call.vertex_hash = bf_shaders::MicrocodeHash(vertex.data(), uint32_t(vertex.size()));
    session.maker().Add({0, call.vertex_hash}, vertex.data(), vertex.size());
    for (uint32_t i = 0; i < 3; ++i) {
      hashes[i] = bf_shaders::MicrocodeHash(pixels[i].data(), uint32_t(pixels[i].size()));
      session.maker().Add({1, hashes[i]}, pixels[i].data(), pixels[i].size());
    }
    s.reset();
    s.programs.mode.value = 4;
    s.targets.surface_info.value = kSize;
    s.targets.color_mask.value = 0xF;
    s.blend.target0.value = 0x00010001;
    s.raster.clip_control.value = 1u << 19;
    s.raster.transform_control.value = 0x3F;
    s.raster.vertex_control.value = 1;
    const float transform[6] = {kSize / 2.0f, kSize / 2.0f, -(kSize / 2.0f), kSize / 2.0f, 1.0f, 0.0f};
    for (uint32_t i = 0; i < 6; ++i) s.view.transform.value[i] = std::bit_cast<uint32_t>(transform[i]);
    s.view.screen_scissor.value[1] = 8192u | 8192u << 16;
    s.view.window_scissor.value[0] = 1u << 31;
    s.view.window_scissor.value[1] = kSize | kSize << 16;
    s.geometry.maximum_index.value = 0xFFFFFF;
    s.geometry.restart_index.value = 0xFFFF;
    const float corners[3][4] = {{-1, -1, 0, 1}, {3, -1, 0, 1}, {-1, 3, 0, 1}};
    for (uint32_t v = 0; v < 3; ++v) {
      for (uint32_t c = 0; c < 4; ++c) put(0, v, c, corners[v][c]);
    }
    std::vector<DrawPart> parts;
    if (split_vertices(4, 0, 3, parts) != SplitFault::kNone || parts.size() != 1) return false;
    call.state = &s;
    call.part = parts[0];
    call.program_control = 2u | 2u << 8;
    call.pixel_loaded = true;
    return true;
  }
};

// Draws of one pipeline whose numbers change from draw to draw: small ones, infinite ones, some that are no number, and
// finite ones so large that a product of them is infinite. The console's product of 0 with any of them is 0, so with a
// 0 in c0 or in c3 every draw paints its own color c2.
// A draw whose numbers are not all small must not get the shader without the tests for a factor of 0
// (../../shaders/matched.h): there its color would be no number. And one whose numbers are must get it.
void test_small_numbers(int32_t index, std::vector<uint8_t>& memory, uint32_t seed) {
  constexpr float kInf = std::numeric_limits<float>::infinity(), kNan = std::numeric_limits<float>::quiet_NaN();
  constexpr float kEdges[] = {65535.996f, -65535.996f, 65536.0f, -65536.0f, kInf, -kInf, kNan, 0x1p100f, 3e38f};
  constexpr uint32_t kCells = NumberDraws::kCells, kCell = NumberDraws::kCell, kSize = NumberDraws::kSize;
  constexpr uint32_t kSmallEdges = 2;
  uint64_t shorts[2] = {}, asked = 0, wrongs = 0;
  for (uint32_t off = 0; off < 2; ++off) {
    const char* const card = std::getenv("BF_RENDER_CARD");
    const std::string card_before = card ? card : "";
    set_environment("BF_RENDER_CARD", "driver=4");  // on every PC the shaders that test their factors themselves
    set_environment("BF_RENDER_FACTS", off ? "0" : "");
    SessionConfig config;
    config.device_index = index;
    config.match = 2;  // each shader that knows its draw is there at the first draw that asks for it
    HostSession session;
    std::string error;
    const bool made = session.create(config, {memory.data(), memory.size()}, &error);
    set_environment("BF_RENDER_CARD", card_before.c_str());
    set_environment("BF_RENDER_FACTS", "");
    if (!check(made, off, "a session for the small numbers")) return;
    std::mt19937 rng(seed * 7 + 3);
    const auto rnd = [&](uint32_t n) { return uint32_t(rng() % n); };
    NumberDraws draws;
    if (!check(draws.begin(session, memory), off, "a triangle")) return;
    DrawCall& call = draws.call;
    bf::device::State& s = draws.s;
    const auto put = [&](uint32_t stage, uint32_t constant, uint32_t component, float value) {
      draws.put(stage, constant, component, value);
    };
    ChangeFinder finder;
    for (uint32_t frame = 0; frame < 24; ++frame) {
      GuestSurface surfaces[5];
      const float black[4] = {};
      clear_target(session, 0x7000, kSize, kSize, 0, black, frame, surfaces);
      call.surfaces[0] = surfaces[0];
      call.frame = frame;
      uint8_t wanted[kCells * kCells][4];
      for (uint32_t cell = 0; cell < kCells * kCells; ++cell) {
        const bool texture = rnd(3) == 0;
        call.pixel_hash = draws.hashes[texture];
        bool small = true;
        // What the shader reads, most of it as the draw before left it: a few numbers change from draw to draw.
        for (uint32_t c = 0; c < 4; ++c) {
          if (cell && rnd(2)) continue;
          const bool first = !texture && rnd(2);  // which factor of the row is the 0
          for (const uint32_t constant : {0u, 1u, 3u}) {
            const bool zero = first ? constant == 0 : constant == 3;
            const float edge = kEdges[rnd(8) ? rnd(kSmallEdges) : rnd(uint32_t(std::size(kEdges)))];
            put(1, constant, c, zero ? (rnd(2) ? 0.0f : -0.0f) : rnd(3) ? float(rnd(200)) - 100.0f : edge);
          }
          put(1, 4, c, 1.0f);
        }
        for (uint32_t c = 0; c < 4; ++c) {
          wanted[cell][c] = uint8_t(rnd(256));
          put(1, 2, c, float(wanted[cell][c]) / 255.0f);
          put(1, 5 + rnd(3), c, kEdges[rnd(uint32_t(std::size(kEdges)))]);  // what no shader reads does not count
          for (const uint32_t constant : {0u, 1u, 3u}) {
            const uint32_t at = bf::device::kShaderConstants + constant;
            const float value = std::bit_cast<float>(s.sent.constants[4 * at + c]);
            // With a texture nobody reads c1, and the row's 0 has to be in c3.
            if (texture && constant == 3) put(1, 3, c, 0.0f);
            else if (!(texture && constant == 1)) small &= std::fabs(value) < 65536.0f;
          }
        }
        if (texture) {
          const uint32_t p = rnd(uint32_t(std::size(NumberDraws::pictures)));
          small &= NumberDraws::pictures[p].small;
          draws.picture(p);
        }
        const uint32_t x = cell % kCells * kCell, y = cell / kCells * kCell;
        s.view.window_scissor.value[0] = x | y << 16 | 1u << 31;
        s.view.window_scissor.value[1] = (x + kCell) | (y + kCell) << 16;
        const auto& stats = session.draws().stats();
        const uint64_t asked_before = stats.small_asked, small_before = stats.small;
        const DrawChanges changes = finder.find(call);
        call.changes = frame % 2 ? &changes : nullptr;  // with a word of what changed most of the draw is kept
        const DrawResult result = session.draw(call);
        call.changes = nullptr;
        if (!check(result == DrawResult::kDrawn, frame, "a draw of the small numbers")) {
          std::printf("   its answer: %u\n", uint32_t(result));
          return;
        }
        check(stats.small_asked - asked_before == !off, frame, "its shader has tests that small numbers do without");
        check(stats.small - small_before == (small && !off), frame,
              small ? "a draw of small numbers goes the short way" : "a draw of a large number goes the short way");
        ++shorts[small];
      }
      const uint32_t address = 0x03000000;
      resolve_target(session, kSize, kSize, address, frame, surfaces);
      HostSession::Picture picture;
      uint32_t wrong = 0;
      if (check(session.read_resolved(address, picture) && picture.width == kSize && picture.height == kSize, frame,
                "the picture of the small numbers")) {
        for (uint32_t y = 0; y < kSize; ++y) {
          for (uint32_t x = 0; x < kSize; ++x) {
            const uint8_t* const got = &picture.texels[4 * size_t(y * kSize + x)];
            wrong += std::memcmp(got, wanted[y / kCell * kCells + x / kCell], 4) != 0;
          }
        }
      }
      check(!wrong, frame, "0 times any number is 0 in every draw");
      wrongs += wrong;
      session.end_frame();
    }
    asked += session.draws().stats().small_asked;
  }
  check(shorts[0] > 1000 && shorts[1] > 1000, 0, "many draws of both kinds");
  std::printf("small numbers: %llu draws of small ones, %llu of others, %llu asked, %llu pixels wrong\n",
              (unsigned long long)shorts[1], (unsigned long long)shorts[0], (unsigned long long)asked,
              (unsigned long long)wrongs);
}

// The shader for small numbers is there, and the first draw comes whose number is huge: its own shader is still to be
// made, and until then it must not get the other one, where 0 times infinity would be no number.
void test_first_huge(int32_t index, std::vector<uint8_t>& memory) {
  const char* const card = std::getenv("BF_RENDER_CARD");
  const std::string card_before = card ? card : "";
  set_environment("BF_RENDER_CARD", "driver=4");  // as in test_small_numbers
  SessionConfig config;
  config.device_index = index;
  config.match = 1;
  HostSession session;
  std::string error;
  const bool made = session.create(config, {memory.data(), memory.size()}, &error);
  set_environment("BF_RENDER_CARD", card_before.c_str());
  NumberDraws draws;
  if (!check(made && draws.begin(session, memory), 0, "a session for the first huge number")) return;
  draws.call.pixel_hash = draws.hashes[0];
  const HostDraws::Stats& d = session.draws().stats();
  for (uint32_t frame = 0; frame < 3; ++frame) {
    const bool huge = frame == 2;
    for (uint32_t c = 0; c < 4; ++c) {
      draws.put(1, 0, c, huge ? 1e30f : 0.5f);
      draws.put(1, 1, c, huge ? 1e30f : 0.5f);
      draws.put(1, 2, c, 1.0f);
      draws.put(1, 3, c, 0.0f);
      draws.put(1, 4, c, 1.0f);
    }
    GuestSurface surfaces[5];
    const float black[4] = {};
    clear_target(session, 0x7000, NumberDraws::kSize, NumberDraws::kSize, 0, black, frame, surfaces);
    draws.call.surfaces[0] = surfaces[0];
    draws.call.frame = frame;
    const uint64_t matched = d.matched;
    check(session.draw(draws.call) == DrawResult::kDrawn, frame, "a draw before the first huge number, and with it");
    if (frame) check(d.matched - matched == !huge, frame, "only the small one has a shader of its own by then");
    resolve_target(session, NumberDraws::kSize, NumberDraws::kSize, 0x03000000, frame, surfaces);
    HostSession::Picture picture;
    bool white = session.read_resolved(0x03000000, picture) && !picture.texels.empty();
    for (const uint8_t one : picture.texels) white &= one == 255;
    check(white, frame, "0 times infinity is 0 while the shader is still to be made");
    session.end_frame();
    session.draws().matched()->wait_idle();
  }
}

// Small numbers and the player's soft shadows make no draw wait that an earlier run knew: its list says which draws have
// numbers that are not small, and what it names is made by the player's setting. A pipeline whose draws have both kinds
// begins with the shader that is right for both. And when the player changes the setting, a draw takes the shader it had
// until the other one is there.
void test_first_look(int32_t index, std::vector<uint8_t>& memory, const std::filesystem::path& folder) {
  std::error_code ignored;
  std::filesystem::remove_all(folder, ignored);
  std::filesystem::create_directories(folder);
  const char* const card = std::getenv("BF_RENDER_CARD");
  const std::string card_before = card ? card : "";
  for (uint32_t run = 0; run < 4; ++run) {
    set_environment("BF_RENDER_CARD", "driver=4");  // as in test_small_numbers
    SessionConfig config;
    config.device_index = index;
    config.match = 1;
    config.compile_workers = true;
    config.compile_threads = 2;
    HostSession session;
    std::string error;
    const bool made = session.create(config, {memory.data(), memory.size()}, &error);
    set_environment("BF_RENDER_CARD", card_before.c_str());
    if (!check(made, run, "a session for the first look")) return;
    NumberDraws draws;
    if (!check(draws.begin(session, memory), run, "a triangle")) return;
    const bool soft = run >= 2;  // the list is of runs without
    if (soft) session.set_soft_shadows(SoftShadowMode::kSoft);
    check(session.open_pipelines(folder / "5841097E.pipelines", &error), run, "a list");
    const auto settle = [&] {
      const auto there = [&] { return session.stored_pipelines().finished() && session.draws().matched()->idle(); };
      for (uint32_t i = 0; i < 5000 && !there(); ++i) {
        session.end_frame();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      return there();
    };
    check(settle(), run, "what it names is made");
    for (const uint32_t constant : {0u, 1u, 2u, 3u, 4u}) {
      for (uint32_t c = 0; c < 4; ++c) draws.put(1, constant, c, 0.5f);
    }
    // The first shader with a small and with a huge number, the second one with a texture of half floats.
    const auto draw_all = [&](uint32_t frame) {
      GuestSurface surfaces[5];
      const float black[4] = {};
      clear_target(session, 0x7000, NumberDraws::kSize, NumberDraws::kSize, 0, black, frame, surfaces);
      draws.call.surfaces[0] = surfaces[0];
      draws.call.frame = frame;
      for (const uint32_t i : {0u, 3u, 1u, 2u}) {
        draws.picture(i == 1 ? 3 : 0);
        draws.put(1, 0, 0, i == 3 ? 1e30f : 0.5f);
        draws.call.pixel_hash = draws.hashes[i % 3];
        check(session.draw(draws.call) == DrawResult::kDrawn, frame, "a draw at the first look");
      }
    };
    const HostDraws::Stats& d = session.draws().stats();
    const MatchedPipelines& matched = *session.draws().matched();
    const uint32_t listed = matched.stats().asked;
    check(listed == (run ? 3 : 0), run, "the list has a shader for each");
    draw_all(0);
    check(d.small_asked == 4 && d.small == 2, run, "two of the draws have small numbers");
    if (run) {
      check(d.matched == 4 && !d.waits, run, "each has a shader at the first look");
      check(matched.stats().asked == listed + 1, run, "the one with both kinds of draws gets its second one");
    }
    check(settle(), run, "all are made");
    draw_all(1);
    check(d.matched == (run ? 8 : 4), run, "and drawn with");
    const uint64_t waits = d.waits, others = matched.stats().asked;
    session.set_soft_shadows(soft ? SoftShadowMode::kOff : SoftShadowMode::kSoft);
    draw_all(2);
    check(d.matched == (run ? 12 : 8) && d.waits == waits, run, "the player's change stops no draw");
    check(matched.stats().asked == others + 1, run, "the one with a shadow gets another shader for it");
    check(settle(), run, "which is made");
    draw_all(3);
    check(d.matched == (run ? 16 : 12) && matched.stats().asked == others + 1, run, "once");
    session.end_frame();
    session.destroy();
  }
}

// Draws that the session remembers over a change of the map. What the next map's list does not name goes back to the
// driver's store meanwhile, so the shader that such a draw remembers is no longer there: it is asked for again and drawn,
// on the next map and back on the first. (Until 25 December 2026 the draw was left out in every picture.) The same when the
// player changed the soft shadows meanwhile: the draw takes the shader of before the change until its own is made.
void test_two_maps(int32_t index, std::vector<uint8_t>& memory, const std::filesystem::path& folder) {
  std::error_code ignored;
  std::filesystem::remove_all(folder, ignored);
  std::filesystem::create_directories(folder);
  const std::filesystem::path file = folder / "5841097E.pipelines", given = folder / "given.matched";
  const std::filesystem::path own = folder / "5841097E.matched";
  const char* const card = std::getenv("BF_RENDER_CARD");
  const std::string card_before = card ? card : "";
  for (uint32_t run = 0; run < 2; ++run) {
    set_environment("BF_RENDER_CARD", "driver=4");  // whose driver keeps what it made, so that a map's go back
    SessionConfig config;
    config.device_index = index;
    config.match = 1;
    config.compile_workers = true;
    config.compile_threads = 2;
    HostSession session;
    std::string error;
    const bool made = session.create(config, {memory.data(), memory.size()}, &error);
    set_environment("BF_RENDER_CARD", card_before.c_str());
    if (!check(made, run, "a session for two maps")) return;
    NumberDraws draws;
    if (!check(draws.begin(session, memory), run, "a triangle")) return;
    check(session.open_pipelines(file, &error, run ? given : std::filesystem::path()), run, "a list");
    const auto settle = [&] {
      const auto there = [&] { return session.stored_pipelines().finished() && session.draws().matched()->idle(); };
      for (uint32_t i = 0; i < 5000 && !there(); ++i) {
        session.end_frame();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      return there();
    };
    for (const uint32_t constant : {0u, 1u, 2u, 3u, 4u}) {
      for (uint32_t c = 0; c < 4; ++c) draws.put(1, constant, c, 0.5f);
    }
    draws.picture(0);
    uint32_t frame = 0;
    // The draw with one of the shaders: how many pictures it was left out in.
    const auto draw = [&](uint32_t which) {
      for (uint32_t out = 0;; ++out) {
        GuestSurface surfaces[5];
        const float black[4] = {};
        clear_target(session, 0x7000, NumberDraws::kSize, NumberDraws::kSize, 0, black, frame, surfaces);
        draws.call.surfaces[0] = surfaces[0];
        draws.call.frame = frame++;
        draws.call.pixel_hash = draws.hashes[which];
        const DrawResult result = session.draw(draws.call);
        session.end_frame();
        if (result == DrawResult::kDrawn || out == 300) return out;
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
      }
    };
    check(settle(), run, "what the menu asks for is made");
    if (!run) {
      for (const uint32_t which : {0u, 1u, 2u}) check(draw(which) < 300, which, "a draw of the first run");
      check(settle(), run, "their shaders are made");
      session.destroy();
      // As the program's list says it: one is the menu's, one the first map's and one the second map's.
      bf_shaders::MatchedList from, to;
      to.open(given);
      uint32_t marked = 0;
      for (bf_shaders::MatchedPipeline one : from.open(own)) {
        bf_shaders::DrawPipeline of;
        if (one.general || bf_shaders::FromStored(one.pipeline, of) != bf_shaders::Stored::kDraw) continue;
        const uint32_t which = uint32_t(std::ranges::find(draws.hashes, of.pixel.hash) - std::begin(draws.hashes));
        one.menu = which == 0, one.maps = uint8_t(which);
        marked += to.add(one);
      }
      check(marked == 3 && to.write(), run, "a list with maps");
      from.close(), to.close();
      std::filesystem::remove(own, ignored);
      continue;
    }
    const HostDraws::Stats& d = session.draws().stats();
    const auto enter = [&](uint8_t map) {
      session.set_scene(Pipelines::Scene::kLoading);
      session.set_next_map(map);
      check(settle(), map, "what the map asks for is made");
      for (uint32_t i = 0; i < 20; ++i) session.end_frame(), std::this_thread::sleep_for(std::chrono::milliseconds(1));
      session.set_scene(Pipelines::Scene::kPlay);
    };
    uint32_t out = 0;
    for (uint32_t round = 0; round < 10; ++round) {
      const uint32_t here = 1 + round % 2, there = 3 - here;
      // Between two maps the player switches the soft shadows on, as a change from Low to Ultra does.
      if (round == 6) session.set_soft_shadows(SoftShadowMode::kSoft);
      enter(uint8_t(here));
      const uint64_t waits = d.waits, matched = d.matched, before = session.stats().late_frames;
      check(draw(here) == 0 && draw(0) == 0 && d.waits == waits, round, "the map's own draw and the menu's wait for nothing");
      const uint32_t left = draw(there);
      check(left < 100, round, "the other map's draw is drawn on this one too");
      check(draw(there) == 0 && d.matched == matched + 4, round, "and from then on, with the shader it knows");
      check(session.stats().late_frames == before + left, round, "the pictures without it are counted");
      out += left;
    }
    std::printf("two maps: left out in %u pictures, %llu waits, %.2f ms, the longest %.2f\n", out,
                (unsigned long long)d.waits, d.waited_ms, d.longest_wait_ms);
  }
}

// A level of ours brings a program of the game's that it has changed (HostSession::add_program), to a run that knows its
// pipelines by the game's own hash: told of it while the level loads, the session has the pipelines and the versions that
// know their textures before the first draw, also after the player changed the MSAA, and that draw waits for nothing. Not
// told, it waits or is left out. A program that no run was drawn with changes nothing, and neither does one told twice.
void test_changed_program(int32_t index, std::vector<uint8_t>& memory, const std::filesystem::path& folder) {
  std::error_code ignored;
  std::filesystem::remove_all(folder, ignored);
  std::filesystem::create_directories(folder);
  const char* const card = std::getenv("BF_RENDER_CARD");
  const std::string card_before = card ? card : "";
  // The first two of NumberDraws with c5 in place of c2.
  const std::vector<uint8_t> changed[2] = {
      NumberDraws::guest({0x00003001, 0x00002000, 0, 0xC80F0000, 0, 0x01000100, 0xC80F0001, 0, 0x81000300,  //
                          0xC80F8000, 0, 0x8B010405}),
      NumberDraws::guest({0x00014001, 0x00002000, 0, 0x90000001, 0x1FFFF688, 0x00004000, 0xC80F0000, 0, 0x81000000,  //
                          0xC80F0001, 0, 0x81000300, 0xC80F8000, 0, 0x8B010405})};
  uint64_t hashes[2];
  for (uint32_t i = 0; i < 2; ++i) hashes[i] = bf_shaders::MicrocodeHash(changed[i].data(), uint32_t(changed[i].size()));
  for (uint32_t run = 0; run < 3; ++run) {  // the game's own, then the changed ones untold and told
    const std::filesystem::path here = folder / std::to_string(run);
    std::filesystem::create_directories(here);
    if (run) {  // both begin with what the first run left
      for (const auto& one : std::filesystem::directory_iterator(folder / "0")) {
        std::filesystem::copy_file(one.path(), here / one.path().filename(), ignored);
      }
    }
    set_environment("BF_RENDER_CARD", "driver=4");  // as in test_two_maps
    SessionConfig config;
    config.device_index = index;
    config.output_width = config.output_height = NumberDraws::kSize;
    config.match = 1;
    config.compile_workers = true;
    config.compile_threads = 2;
    HostSession session;
    std::string error;
    const bool made = session.create(config, {memory.data(), memory.size()}, &error);
    set_environment("BF_RENDER_CARD", card_before.c_str());
    if (!check(made, run, "a session for a changed program")) return;
    NumberDraws draws;
    if (!check(draws.begin(session, memory), run, "a triangle")) return;
    check(session.open_pipelines(here / "5841097E.pipelines", &error), run, "a list");
    const auto settle = [&] {
      const auto there = [&] { return session.stored_pipelines().finished() && session.draws().matched()->idle(); };
      for (uint32_t i = 0; i < 5000 && !there(); ++i) {
        session.end_frame();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      return there();
    };
    for (const uint32_t constant : {0u, 1u, 2u, 3u, 4u, 5u}) {
      for (uint32_t c = 0; c < 4; ++c) draws.put(1, constant, c, 0.5f);
    }
    draws.picture(0);
    uint32_t frame = 0;
    const auto draw = [&](uint64_t hash) {  // how many pictures it was left out in
      for (uint32_t out = 0;; ++out) {
        GuestSurface surfaces[5];
        const float black[4] = {};
        clear_target(session, 0x7000, NumberDraws::kSize, NumberDraws::kSize, 0, black, frame, surfaces);
        draws.call.surfaces[0] = surfaces[0];
        draws.call.frame = frame++;
        draws.call.pixel_hash = hash;
        const DrawResult result = session.draw(draws.call);
        session.end_frame();
        if (result == DrawResult::kDrawn || out == 300) return out;
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
      }
    };
    check(settle(), run, "what earlier runs knew is made");
    if (!run) {
      check(draw(draws.hashes[0]) < 300 && draw(draws.hashes[1]) < 300, run, "the draws of the first run");
      check(settle(), run, "their shaders are made");
      session.destroy();
      continue;
    }
    const HostDraws::Stats& d = session.draws().stats();
    const MatchedPipelines& matched = *session.draws().matched();
    const uint32_t before = matched.stats().asked;
    session.set_scene(Pipelines::Scene::kLoading);
    session.set_next_map(1);
    if (run == 2) {
      for (uint32_t i = 0; i < 2; ++i) session.add_program(hashes[i], draws.hashes[i], changed[i].data(), changed[i].size());
      check(matched.stats().asked == before + 2, run, "each has a version that knows its textures, before any draw");
      session.add_program(hashes[0], draws.hashes[0], changed[0].data(), changed[0].size());
      session.add_program(hashes[0] + 1, draws.hashes[2], changed[0].data(), changed[0].size());  // that one never drew
      check(matched.stats().asked == before + 2, run, "and no more when it is told again, or of one that no run knew");
      check(settle(), run, "what a changed program needs is made");
    } else {
      for (uint32_t i = 0; i < 2; ++i) session.maker().Add({1, hashes[i]}, changed[i].data(), changed[i].size());
      check(settle(), run, "the map is there");
    }
    session.set_scene(Pipelines::Scene::kPlay);
    const uint32_t out = draw(hashes[0]) + draw(hashes[1]);
    if (run == 2) check(!out && !d.waits && d.matched == 2, run, "the first draw of a changed program waits for nothing");
    else check(out || d.waits, run, "one that nobody told of is waited for");
    check(settle(), run, "all are made");
    uint32_t after = 0;
    if (run == 2) {
      session.set_msaa(2);
      check(settle(), run, "what it needs with another MSAA is made");
      const uint64_t waits = d.waits;
      after = draw(hashes[0]) + draw(hashes[1]);
      check(!after && d.waits == waits, run, "and its first draw waits for nothing with that either");
    }
    std::printf("changed programs: %s, left out in %u pictures, %u after the MSAA changed\n", run == 2 ? "told" : "not told",
                out, after);
    session.end_frame();
    session.destroy();
  }
}

// A pass that reads what it draws into draws into another image on the cards of AMD, and nowhere else.
void test_beside(int32_t index, std::vector<uint8_t>& memory) {
  struct Case {
    const char* card;
    const char* beside;  // BF_RENDER_BESIDE
    bool on;
  };
  const Case cases[] = {{"amd", "", true},       {"driver=2", "", true},  {"driver=3", "", true},  {"intel", "", false},
                        {"driver=4", "", false}, {"driver=6", "", false}, {"old", "", false},      {"amd", "0", false},
                        {"driver=4", "1", true}};
  const char* card = std::getenv("BF_RENDER_CARD");
  const std::string card_before = card ? card : "";
  const char* way = std::getenv("BF_RENDER_BESIDE");
  const std::string way_before = way ? way : "";
  uint32_t step = 0;
  for (const Case& c : cases) {
    set_environment("BF_RENDER_CARD", c.card);
    set_environment("BF_RENDER_BESIDE", c.beside);
    SessionConfig config;
    config.device_index = index;
    HostSession session;
    std::string error;
    const bool made = session.create(config, {memory.data(), memory.size()}, &error);
    set_environment("BF_RENDER_CARD", card_before.c_str());
    set_environment("BF_RENDER_BESIDE", way_before.c_str());
    if (!check(made, step, "a session for the passes beside a picture")) {
      std::printf("   as \"%s\": %s\n", c.card, error.c_str());
      return;
    }
    if (!check(session.targets().beside() == c.on, step, "whether a pass draws beside the picture it reads"))
      std::printf("   as \"%s\" with \"%s\"\n", c.card, c.beside);
    ++step;
  }
}

// Host MSAA changed while playing (HostSession::set_msaa): the target of the output's size gets a twin of the new number,
// one of another size gets none, and both keep the picture they had.
void test_msaa_change(int32_t index, std::vector<uint8_t>& memory, uint32_t seed) {
  std::string error;
  SessionConfig config;
  config.device_index = index;
  config.output_width = 160, config.output_height = 96;
  config.msaa = seed % 2 ? 1 : 4;
  HostSession session;
  if (!check(session.create(config, {memory.data(), memory.size()}, &error), 0, "a session whose MSAA changes")) return;
  std::mt19937 rng(seed * 11 + 5);
  static constexpr int32_t kAsked[] = {4, 2, 0, 1, 3, 8, 2, 1, 4, 4};  // as the setting is read: 0 is 1, 3 is 2, 8 is 4
  static constexpr uint32_t kSamples[] = {4, 2, 1, 1, 2, 4, 2, 1, 4, 4};
  for (uint32_t i = 0; i < std::size(kAsked); ++i) {
    GuestSurface surfaces[2][5];
    float color[2][4];
    for (int which = 0; which < 2; ++which) {  // the output's size, then a smaller surface
      for (float& c : color[which]) c = float(rng() % 256) / 255.0f;
      clear_target(session, 0x4000 + 0x100 * which, which ? 64 : 160, which ? 32 : 96, which ? 40 : 0, color[which], i,
                   surfaces[which]);
    }
    session.set_msaa(kAsked[i]);
    const Target* output = session.targets().get(surfaces[0][0]);
    const Target* other = session.targets().get(surfaces[1][0]);
    check(session.msaa_samples() == kSamples[i] && output && output->msaa_samples == kSamples[i] &&
              bool(output->msaa) == (kSamples[i] > 1),
          i, "the output's target has a twin of the new number");
    check(other && !other->msaa, i, "a smaller target has none");
    for (int which = 0; which < 2; ++which) {
      const uint32_t address = 0x1A000000u + 0x40000u * (2 * i + which);
      resolve_target(session, which ? 64 : 160, which ? 32 : 96, address, i, surfaces[which]);
      HostSession::Picture picture;
      if (!check(session.read_resolved(address, picture), i, "the picture after a change is read back")) continue;
      uint8_t wanted[4];
      texel_of(color[which], picture.format, wanted);
      uint32_t bad = 0;
      for (size_t at = 0; at < picture.texels.size(); ++at) bad += picture.texels[at] != wanted[at % 4];
      check(bad == 0, i, "the picture of before a change");
    }
    session.end_frame();
  }
  check(session.stats().failed_submits == 0, 0, "no submit failed");
  std::printf("MSAA changed while playing: %u twins made\n", uint32_t(session.targets().msaa_stats().twins));
}

// The hook of the features' driver (SessionHook): a draw it leaves out, and its call between a clear's colors and its
// depth, or between a Resolve's copy and its depth clear. In the call the test resolves and reads back what the
// targets hold then, which also submits the command buffer, so the session goes on in another one.
struct TestHook : SessionHook {
  HostSession* session = nullptr;
  const GuestSurface (*surfaces)[5] = nullptr;
  uint32_t address = 0, width = 0, height = 0;
  bool draws = true;
  uint32_t starts = 0, clears = 0, by_resolve = 0;
  float depth = -1.0f;
  uint8_t color[4] = {};

  // The depth target's first value and the color target's first texel, each by a Resolve of its own.
  void look() {
    for (uint32_t source : {4u, 0u}) {
      HostResolveCall resolve;
      resolve.has_texture = true;
      resolve.fetch[1] = (address + (source ? 0x100000u : 0u)) | (source ? 22u : 6u);  // k_24_8 and k_8_8_8_8
      resolve.fetch[2] = (width - 1) | (height - 1) << 13;
      resolve.fetch[5] = 1u << 9;
      resolve.dest_info = (source ? 22u : 6u) << 7;
      resolve.flags = source;
      ResolvePlan plan;
      plan.source = source;
      plan.copy = source ? ResolveCopy::kRaw : ResolveCopy::kConvert;
      session->resolve(plan, resolve, *surfaces);
      HostSession::Picture picture;
      if (!check(session->read_resolved(resolve.fetch[1] & 0xFFFFF000u, picture) && picture.bytes_per_texel == 4, 0,
                 "the hook reads a target back")) {
        return;
      }
      std::memcpy(source ? static_cast<void*>(&depth) : static_cast<void*>(color), picture.texels.data(), 4);
    }
  }

  bool draw_start(const DrawCall&) override {
    ++starts;
    return draws;
  }
  void depth_clear(Target& target, bool resolve) override {
    check(target.depth, 0, "the hook is told a depth target");
    ++(resolve ? by_resolve : clears);
    look();
  }
};

void test_hook(const char* set_path, int32_t index, std::vector<uint8_t>& memory, uint32_t seed) {
  std::string error;
  SessionConfig config;
  config.set_path = set_path;
  config.device_index = index;
  HostSession session;
  if (!check(session.create(config, {memory.data(), memory.size()}, &error), 0, "the hook's session")) return;
  std::mt19937 rng(seed * 13 + 5);
  TestHook hook;
  hook.session = &session;
  session.set_hook(&hook);
  bf::device::State state;
  float z = 0.0f, color[4] = {0, 0, 0, 0};
  uint32_t clears = 0, by_resolve = 0;
  auto near_z = [](float a, float b) { return std::abs(a - b) < 1e-6f; };
  for (uint32_t frame = 0; frame < 12; ++frame) {
    const uint32_t width = 8 + rng() % 90, height = 8 + rng() % 90, base = rng() % 32;
    GuestSurface surfaces[5];
    surfaces[0] = read_surface(0x5000 + 0x100 * frame, false, width, base, (width - 1) << 18 | (height - 1) << 3);
    surfaces[4] = read_surface(0x9000 + 0x100 * frame, true, width, base + 40, (width - 1) << 18 | (height - 1) << 3);
    hook.surfaces = &surfaces;
    hook.address = 0x1D000000u + 0x4000u * (frame % 8);
    hook.width = width, hook.height = height;
    DrawCall call;
    call.state = &state;
    call.frame = frame;
    hook.draws = rng() % 2 == 0;
    const uint32_t starts = hook.starts;
    check(session.draw(call) == (hook.draws ? DrawResult::kEdramMode : DrawResult::kLeftOut) &&
              hook.starts == starts + 1,
          frame, "a draw asks the hook once, and is left out when it says so");
    bool known = false;
    for (uint32_t step = 0; step < 6; ++step) {
      ClearPlan clear;
      float next[4];
      for (float& c : next) c = float(rng() % 256) / 255.0f;
      const float next_z = float(1 + rng() % 254) / 256.0f;
      const uint32_t kind = known ? rng() % 4 : 0;
      hook.depth = -1.0f;
      if (kind == 0 || kind == 1) {
        // Color 0 and the depth in one plan, the depth's operation first.
        for (int k = 0; k < 4; ++k) clear.color[k] = next[k];
        clear.z = next_z;
        ClearOp depth;
        depth.depth = depth.stencil = true;
        depth.rect = {0, 0, int32_t(width), int32_t(height)};
        clear.ops.push_back(depth);
        ClearOp first;
        first.target = 0;
        first.color = true;
        first.rect = depth.rect;
        clear.ops.push_back(first);
        const ClearCounts counts = session.clear(clear, surfaces);
        ++clears;
        check(counts.cleared == 2 && hook.clears == clears, frame, "the clear of both told the hook once");
        for (int k = 0; k < 4; ++k) {
          check(hook.color[k] == uint8_t(std::lround(next[k] * 255.0f)), frame, "the colors are cleared before the hook");
          color[k] = next[k];
        }
        if (known) check(near_z(hook.depth, z), frame, "the depth is not cleared before the hook");
        z = next_z;
        known = true;
      } else if (kind == 2) {
        // The stencil alone: the hook is not told, the depth stays.
        ClearOp stencil;
        stencil.stencil = true;
        stencil.rect = {0, 0, int32_t(width), int32_t(height)};
        clear.ops.push_back(stencil);
        session.clear(clear, surfaces);
        check(hook.clears == clears, frame, "a clear of the stencil alone does not tell the hook");
      } else {
        // A Resolve of the depth that clears it after the copy.
        HostResolveCall resolve;
        resolve.has_texture = true;
        resolve.flags = 0x204;
        resolve.fetch[1] = (hook.address + 0x200000u) | 22u;
        resolve.fetch[2] = (width - 1) | (height - 1) << 13;
        resolve.fetch[5] = 1u << 9;
        resolve.dest_info = 22u << 7;
        resolve.z = next_z;
        ResolvePlan plan;
        plan.source = 4;
        plan.copy = ResolveCopy::kRaw;
        const HostResolveCounts counts = session.resolve(plan, resolve, surfaces);
        ++by_resolve;
        check(counts.copies == 1 && counts.clears.cleared == 1 && hook.by_resolve == by_resolve, frame,
              "the Resolve copies, tells the hook and clears");
        check(near_z(hook.depth, z), frame, "the depth is not cleared when a Resolve tells the hook");
        HostSession::Picture picture;
        float copied = -1.0f;
        if (session.read_resolved(hook.address + 0x200000u, picture)) std::memcpy(&copied, picture.texels.data(), 4);
        check(near_z(copied, z), frame, "the Resolve's copy is the depth before the clear");
        z = next_z;
      }
      hook.look();
      check(near_z(hook.depth, z), frame, "the depth after the step");
      for (int k = 0; k < 4; ++k) {
        check(hook.color[k] == uint8_t(std::lround(color[k] * 255.0f)), frame, "the color after the step");
      }
    }
    session.end_frame();
  }
  check(clears && by_resolve, 0, "both kinds of depth clear ran");
  check(session.stats().results[uint32_t(DrawResult::kLeftOut)] + session.stats().results[uint32_t(DrawResult::kEdramMode)] ==
            session.stats().draws,
        0, "the draws left out are counted");
  check(session.stats().failed_submits == 0, 0, "no submit failed");
  session.set_hook(nullptr);
  std::printf("hook: %u clears, %u by a Resolve, %u draws asked\n", hook.clears, hook.by_resolve, hook.starts);
}

// The storage of shaders and pipelines (HostSession::open_pipelines): a run without one makes it, the next one opens it,
// and a file that holds no driver's results is not given to the driver. What a full one makes is measured on the game's
// own (tools/bench.py --list), since its shaders are the game's.
void test_storage(int32_t index, const std::filesystem::path& folder, std::vector<uint8_t>& memory) {
  using Found = bf_shaders::ShaderStore::Found;
  using Owner = bf_shaders::CacheOwner;
  const std::filesystem::path file = folder / "5841097E.pipelines";
  std::error_code ignored;
  std::filesystem::remove_all(folder, ignored);
  for (uint32_t run = 0; run < 3; ++run) {
    HostSession session;
    SessionConfig config;
    config.device_index = index;
    std::string error;
    if (!check(session.create(config, {memory.data(), memory.size()}, &error), run, "a session for the storage")) return;
    const StoredPipelines& s = session.stored_pipelines();
    check(!s.open && !s.finished(), run, "no storage before it is opened");
    check(session.open_pipelines(file, &error) && s.open, run, "the storage is opened");
    check(s.found == (run ? Found::kWhole : Found::kNothing) && !s.records && !s.both().asked, run, "an empty storage");
    check(s.cache == (run == 2 ? Owner::kDamaged : Owner::kNone), run, "whose the driver's results are");
    check(!session.open_pipelines(file, &error), run, "a storage is opened once");
    session.end_frame();
    check(s.finished() && !s.both().made && !s.both().failed && !s.cache_bytes, run,
          "nothing is left to make, and nothing is written");
    session.destroy();
    check(!s.open && std::filesystem::exists(file), run, "the storage is closed with the session");
    if (run == 1) std::ofstream(folder / "5841097E.vkcache") << std::string(100, 'x');
  }
}

void set_results_file(const char* value) {
#ifdef _WIN32
  _putenv_s("BF_RENDER_RESULTS_FILE", value);
#else
  setenv("BF_RENDER_RESULTS_FILE", value, 1);
#endif
}

// A storage with pipelines of two shaders of one instruction each, and a list of what the runs before were drawn with, as
// it comes with the program: what the menu needs is made first, then what the maps need, and the rest once for the
// driver's own store. The next start makes no more than the list names. One that the list names is not in the storage, and
// it is made all the same. `results`: BF_RENDER_RESULTS_FILE.
void test_parts(int32_t index, const std::filesystem::path& folder, std::vector<uint8_t>& memory, const char* results) {
  set_results_file(results);
  std::error_code ignored;
  std::filesystem::remove_all(folder, ignored);
  std::filesystem::create_directories(folder);
  const std::filesystem::path file = folder / "5841097E.pipelines", given = folder / "given.matched";
  // One exec with one ALU instruction, max(c0, c0), into the position or the first color, as guest memory has it.
  const auto guest = [](std::initializer_list<uint32_t> words) {
    std::vector<uint8_t> out;
    for (uint32_t w : words) {
      for (int shift = 24; shift >= 0; shift -= 8) out.push_back(uint8_t(w >> shift));
    }
    return out;
  };
  const std::vector<uint8_t> codes[2] = {guest({0x00001001, 0x00002000, 0, 0xC80F803E, 0, 0x02000000}),
                                         guest({0x00001001, 0x00002000, 0, 0xC80F8000, 0, 0x02000000})};
  constexpr uint32_t kPlain = 12, kMsaa = 4, kOfList = kPlain + kMsaa;  // the last one is in the list alone
  SessionConfig config;
  config.device_index = index;
  config.compile_workers = true;
  config.compile_threads = 3;
  config.match = 1;
  std::string error;
  std::vector<bf_shaders::StoredPipeline> records;
  {
    HostSession session;
    if (!check(session.create(config, {memory.data(), memory.size()}, &error), 0, "a session for the formats")) return;
    Target* const color = session.targets().get(read_surface(0x100, false, 16, 0, 15u << 18 | 15u << 3));
    if (!check(color != nullptr, 0, "a target for them")) return;
    bf_shaders::ShaderStore store;
    bf_shaders::StorageContents nothing;
    bf_shaders::ShaderStore::Found found;
    check(store.Open(file, nothing, &found, &error), 0, "a storage to fill");
    bf_shaders::TranslationKey keys[2];
    for (uint8_t type = 0; type < 2; ++type) {
      const bf_shaders::ShaderKey key{type, bf_shaders::MicrocodeHash(codes[type].data(), uint32_t(codes[type].size()))};
      store.AddShader(key, codes[type].data(), codes[type].size());
      keys[type] = {type, key.hash, 0};
      store.AddTranslation(keys[type]);
    }
    for (uint32_t n = 0; n <= kOfList; ++n) {
      const uint32_t i = n < kOfList ? n % kPlain : kPlain;  // the last ones are the first ones with four samples
      bf_shaders::DrawPipeline p;
      p.vertex = keys[0], p.pixel = keys[1];
      p.state.color_targets = 1;
      p.state.depth_compare = VK_COMPARE_OP_ALWAYS;
      p.state.cull_mode = uint8_t(i % 3);
      p.state.targets[0].enable = 1;
      p.state.targets[0].src = p.state.targets[0].src_alpha = VK_BLEND_FACTOR_ONE;
      p.state.targets[0].dst = p.state.targets[0].dst_alpha = uint8_t(i / 3);
      p.state.targets[0].write_mask = 15;
      p.formats[0] = uint32_t(color->format);
      p.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
      p.samples = n < kPlain || n == kOfList ? 1 : 4;
      records.emplace_back();
      check(bf_shaders::ToStored(p, records.back()), n, "its record");
      if (n < kOfList) store.AddPipeline(records.back());
    }
  }
  bf_shaders::MatchedList list;
  list.open(given);
  bf_shaders::PixelState state;
  state.color_exp_bias[0] = 0x3F800000;
  const auto name = [&](uint32_t which, bool general, bool menu, uint8_t maps, uint8_t first = 0) {
    check(list.add({records[which], state, 0, {}, general, menu, maps, first}), which, "a record of the program's list");
  };
  name(3, false, false, 1, 1), name(4, true, false, 6, 2), name(5, true, false, 0);
  name(0, false, true, 0), name(1, true, true, 3), name(kOfList, false, true, 0);
  check(list.write(), 0, "the program's list");
  list.close();
  const std::filesystem::path made = folder / "5841097E.made", cache = folder / "5841097E.vkcache";
  constexpr uint64_t kSmall = 4096;
  for (uint32_t run = 0; run < 4; ++run) {
    // Run 2 has the driver's store as before and no word of what is in it, run 3 no list from the program.
    if (run == 2) std::filesystem::remove(made, ignored);
    if (run == 1 && std::filesystem::file_size(cache, ignored) < kSmall) {  // one with results in it, from before
      std::ifstream in(cache, std::ios::binary);
      std::vector<char> all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      in.close();
      check(all.size() > 48, run, "the small file has the driver's head and the setting");
      all.insert(all.begin() + 32, size_t(1) << 20, '\0');
      std::ofstream(cache, std::ios::binary).write(all.data(), std::streamsize(all.size()));
    }
    HostSession session;
    if (!check(session.create(config, {memory.data(), memory.size()}, &error), run, "a session for its parts")) return;
    const StoredPipelines& s = session.stored_pipelines();
    Pipelines& pipelines = *session.draws().pipelines();
    const bool keeps = pipelines.driver_keeps();
    if (run) session.set_next_map(uint8_t(run));  // it may be known before the list is
    check(session.open_pipelines(file, &error, run == 3 ? std::filesystem::path() : given) && s.open, run, "it is opened");
    check(s.with_results == (*results ? *results == '1' : !keeps), run, "whether the driver's results go to a file");
    check(s.cache == (run ? bf_shaders::CacheOwner::kOurs : bf_shaders::CacheOwner::kNone), run, "whose they are");
    const auto wait = [&](auto&& until) {
      for (uint32_t frame = 0; frame < 5000 && !until(); ++frame) {
        session.end_frame();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      session.end_frame();
      return until();
    };
    check(wait([&] { return s.finished() && pipelines.through(Turn::kDriver); }), run, "all of it is made");
    check(session.next_map() == run && !session.next_map_first() && session.next_map_ms() == 0.0, run,
          "nothing is left of the next map either");
    // The list brings the one that it alone has, with MSAA and without, and the two with MSAA that no run was drawn with.
    const bool listed = run < 3;
    check(s.records == kPlain + kMsaa && s.of_list == (listed ? 4 : 0) && s.other_msaa == kMsaa + (listed ? 3 : 0) &&
              !s.both().failed, run, "what the storage has, and what the list brings");
    if (run == 3) {
      check(s.page.asked == kPlain && s.page.made == kPlain && !s.level.asked && !s.rest, run,
            "without a list everything is made before the menu");
      break;
    }
    check(s.given == 6 && s.matched_known == 3 && s.general_known == 3, run, "what the list names");
    // The second run knows that the driver has the maps' in its store, and nobody waits for them.
    const bool knows = run == 1 && keeps;
    const uint32_t of_maps = knows ? 0 : 3;
    check(s.page.asked == 3 && s.page.made == 3 && s.level.asked == of_maps && s.level.made == of_maps, run,
          "three for the menu and three for the maps");
    if (keeps) {
      // Of the three one is of map 1, one of the maps 2 and 4, and one of nobody knows which: every map gets that. The
      // second one is made in run 2 already, whose map is 2.
      const uint32_t two = run == 2;
      const auto rests = [&](uint8_t map) {
        session.set_next_map(map);
        check(wait([&] { return !session.next_map_first() && session.next_map_ms() == 0.0; }), run, "what a map needs is there");
        return pipelines.resting();
      };
      check(pipelines.resting() == (run ? 1 : 3), run, "what the next map does not need rests");
      check(rests(1) == 1 - two && rests(8) == 2 - two && rests(4) == 1 && rests(1) == 0, run,
            "a twin rests again when its map goes, a pipeline that was made stays");
      session.set_next_map(uint8_t(run));
    }
    const uint32_t rest = kPlain + 1 - 3;  // all that are not made as they are
    check(s.rest == (run == 1 && keeps ? 0 : rest), run, "the others once, when the driver keeps them");
    check(pipelines.prepared(Turn::kDriver).made == s.rest && std::filesystem::exists(made) == keeps, run, "and that is noted");
    // What rests is made for the driver's store without a word in our file.
    check(!run || (run == 2 && keeps) || !s.cached_known || !s.with_results || s.both().cached == s.both().made, run,
          "the driver had them in its results");
    check(wait([&] { return s.cache_bytes != 0 || run > !s.with_results; }), run, "the first run writes those");
    check(s.with_results || std::filesystem::file_size(cache, ignored) < kSmall, run,
          "without results the file says whose the last run was, and one from before gives its place back");
    session.set_msaa(4);
    const uint32_t both = knows ? 6 : 12;
    check(wait([&] { return s.finished() && s.both().asked == both; }) && s.both().made == both && s.page.made == 6, run,
          "with another setting what the list names is made for that one");
    check(wait([&] { return pipelines.through(Turn::kDriver); }), run, "and a rest");
    check(s.rest == (run == 1 && keeps ? 0 : rest + kMsaa + 3 - 3), run, "which is made once too");
    session.destroy();
  }
}

// An effect: one compute pipeline that does nothing. Its size is the only thing that tells one from another.
struct SmallEffect {
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkPipeline pipeline = VK_NULL_HANDLE;
  bool create(backend::Device& device, uint32_t size) {
    const uint32_t words[] = {0x07230203, 0x00010000, 0, 5, 0,
                              0x00020011, 1,                      // OpCapability Shader
                              0x0003000E, 0, 1,                   // OpMemoryModel Logical GLSL450
                              0x0005000F, 5, 1, 0x6E69616D, 0,    // OpEntryPoint GLCompute %1 "main"
                              0x00060010, 1, 17, size, 1, 1,      // OpExecutionMode %1 LocalSize
                              0x00020013, 2, 0x00030021, 3, 2,    // void, void()
                              0x00050036, 2, 1, 0, 3, 0x000200F8, 4, 0x000100FD, 0x00010038};
    VkShaderModuleCreateInfo code{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    code.codeSize = sizeof(words), code.pCode = words;
    VkPipelineLayoutCreateInfo layouts{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT, info.stage.pName = "main";
    const bool made =
        device.fn.vkCreateShaderModule(device.handle, &code, nullptr, &info.stage.module) == VK_SUCCESS &&
        device.fn.vkCreatePipelineLayout(device.handle, &layouts, nullptr, &layout) == VK_SUCCESS &&
        (info.layout = layout,
         device.fn.vkCreateComputePipelines(device.handle, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline) == VK_SUCCESS);
    device.fn.vkDestroyShaderModule(device.handle, info.stage.module, nullptr);
    return made && pipeline;
  }
  void destroy(backend::Device& device) {
    device.fn.vkDestroyPipeline(device.handle, pipeline, nullptr);
    device.fn.vkDestroyPipelineLayout(device.handle, layout, nullptr);
  }
};

// The session's workers make the pipelines of the effects ahead (../../backend/pool.h), and the thread that draws finds
// them.
void test_effects_ahead(int32_t index, std::vector<uint8_t>& memory) {
  for (const bool workers : {false, true}) {
    HostSession session;
    SessionConfig config;
    config.device_index = index;
    config.compile_workers = workers;
    config.compile_threads = 2;
    std::string error;
    if (!check(session.create(config, {memory.data(), memory.size()}, &error), workers, "a session for the effects")) return;
    backend::Device& device = session.device();
    if (!check(device.pool != nullptr, workers, "it has a pool")) return;
    session.end_frame();  // this thread draws from now on
    auto rehearse = [&](uint32_t size, backend::Pool::Turn turn) {
      return device.pool->rehearse("a small effect", [&device, size] {
        SmallEffect trial;
        trial.create(device, size);
        trial.destroy(device);
      }, turn);
    };
    for (uint32_t wait = 0; wait < 20000 && device.pool->busy(); ++wait)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    const uint32_t own = uint32_t(device.pool->stats().by_workers);  // the session's copies
    check((own != 0) == workers, workers, "the session's own are made too");
    const auto first = rehearse(1, backend::Pool::Turn::kFirst), second = rehearse(2, backend::Pool::Turn::kBehind);
    for (uint32_t wait = 0; wait < 20000 && !(first->ready() && second->ready()); ++wait)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    check(first->ready() && second->ready(), workers, "the rehearsals are ready");
    const backend::Pool::Stats before = device.pool->stats();
    check(before.by_workers == own + (workers ? 2 : 0) && !before.here, workers,
          "the workers made both pipelines, if there are any");
    for (uint32_t size = 1; size <= 3; ++size) {
      SmallEffect effect;
      check(effect.create(device, size), workers, "the effect");
      effect.destroy(device);
    }
    const backend::Pool::Stats after = device.pool->stats();
    check(after.here == (workers ? 1 : 3) && after.found == (workers ? 2 : 0) && after.kept == before.kept + after.here,
          workers, "this thread made what nobody had made before");
    session.end_frame();
    for (uint32_t size = 4; size < 40; ++size) rehearse(size, backend::Pool::Turn::kBehind);
    session.destroy();  // with work left
  }
}

// The file that a tape's own thread writes (../src/tape.h): all that was added, in its order, whatever the size of the
// pieces, and `written` says no more than what is so.
void test_tape_file(const std::filesystem::path& file, uint32_t seed) {
  std::mt19937 rng(seed);
  std::vector<char> all;
  for (uint32_t round = 0; round < 3; ++round) {
    std::FILE* const out = std::fopen(file.string().c_str(), "wb");
    if (!check(out != nullptr, round, "a file for a tape")) return;
    all.clear();
    {
      TapeFile tape(out);
      const uint32_t pieces = round ? 40 : 0;  // an empty one too
      for (uint32_t i = 0; i < pieces; ++i) {
        std::vector<char> piece(i % 8 ? rng() % 5000 : rng() % (20u << 20));
        for (size_t at = 0; at < piece.size(); at += 1 + rng() % 64) piece[at] = char(rng());
        tape.add(piece.data(), piece.size());
        all.insert(all.end(), piece.begin(), piece.end());
      }
      check(!tape.written(), round, "a tape that still grows is not written");
      tape.close();
      if (round == 1) {
        for (uint32_t wait = 0; wait < 10000 && !tape.written(); ++wait)
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        check(tape.written(), round, "a tape is written behind its end");
      }
    }  // round 2: whoever lets it go waits for the disk
    std::ifstream in(file, std::ios::binary);
    std::vector<char> back((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    check(back == all, round, "the tape's file holds what was added");
  }
  std::error_code ignored;
  std::filesystem::remove(file, ignored);
}

int main(int argc, char** argv) {
  uint32_t seed = 1, frames = 50;
  int32_t index = -1;
  const char* set_path = nullptr;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) seed = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--frames") && i + 1 < argc) frames = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--device") && i + 1 < argc) index = std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--set") && i + 1 < argc) set_path = argv[++i];
  }
  if (!set_path) {
    std::printf("FAIL give a scratch file for the set with --set\n");
    return 2;
  }
  std::vector<uint8_t> memory(size_t(64) << 20);  // guest physical memory: nothing here reads it
  std::string error;
  {
    // A set as it is made for this device: its configuration is the one a session without a set file works out.
    HostSession session;
    SessionConfig config;
    config.device_index = index;
    if (!session.create(config, {memory.data(), memory.size()}, &error)) {
      std::printf("FAIL session without a set: %s\n", error.c_str());
      return 2;
    }
    bf_shaders::PreparedSet set;
    set.SetConfig(session.maker().config_text(), session.maker().config_hash());
    if (!set.Write(set_path, &error)) {
      std::printf("FAIL the set could not be written: %s\n", error.c_str());
      return 2;
    }
  }
  test_tape_file(std::filesystem::path(set_path).parent_path() / "piece.tape", seed);
  test_storage(index, std::filesystem::path(set_path).parent_path() / "storage", memory);
  for (const char* results : {"0", "1", ""}) {
    test_parts(index, std::filesystem::path(set_path).parent_path() / "parts", memory, results);
  }
  test_effects_ahead(index, memory);
  test_scale_per_axis(set_path, index, memory);
  test_light_order(index, memory, seed);
  test_msaa_change(index, memory, seed);
  if (seed == 1) {
    test_products(index, memory), test_own_slopes(index, memory), test_short_ways(index, memory);
    test_exact_tiles(index, memory);
    test_beside(index, memory);
  }
  test_small_numbers(index, memory, seed);
  if (seed == 1) test_first_huge(index, memory);
  if (seed == 1) test_first_look(index, memory, std::filesystem::path(set_path).parent_path() / "first");
  if (seed == 1) test_two_maps(index, memory, std::filesystem::path(set_path).parent_path() / "maps");
  if (seed == 1) test_changed_program(index, memory, std::filesystem::path(set_path).parent_path() / "changed");
  if (seed % 2 == 0) set_path = "";  // no set file, as the program runs
  SessionConfig config;
  config.set_path = set_path;
  config.device_index = index;
  config.validation = true;  // when the PC has the layer; its absence is no error
  config.draws_per_submit = 7;  // several submits a frame
  HostSession session;
  if (!session.create(config, {memory.data(), memory.size()}, &error)) {
    std::printf("FAIL session: %s\n", error.c_str());
    return 2;
  }
  std::printf("device: %s, seed %u\n", session.device_name(), seed);
  check(session.surface() == nullptr, 0, "no surface without a window");
  std::mt19937 rng(seed);
  auto rnd = [&](uint32_t n) { return uint32_t(rng() % n); };

  Blitter blitter;  // the test's own, for the copies of the front buffer's view
  check(blitter.create(session.device(), session.device().graphics, &error), 0, "the test's blitter");
  // Binary semaphores: each frame signals one and the next frame waits for it.
  VkSemaphore semaphores[2] = {};
  for (VkSemaphore& semaphore : semaphores) {
    VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    check(session.device().fn.vkCreateSemaphore(session.device().handle, &info, nullptr, &semaphore) == VK_SUCCESS,
          0, "a binary semaphore");
  }
  uint64_t last_point = 0;

  bf::device::State state;  // no EDRAM mode: every draw stops at the first check
  uint64_t draws = 0, resolves = 0, fronts = 0;
  for (uint32_t frame = 0; frame < frames; ++frame) {
    const uint32_t width = 1 + rnd(96), height = 1 + rnd(96);
    const uint32_t base = rnd(64);  // EDRAM tiles
    float color[4];
    for (int k = 0; k < 4; ++k) color[k] = float(rnd(256)) / 255.0f;
    // Into a k_8_8_8_8 texture of the surface's size, at its own page, the whole surface.
    const uint32_t address = 0x1F000000u + 0x40000u * (frame % 64);
    GuestSurface surfaces[5];
    clear_target(session, 0x1000 + 0x100 * frame, width, height, base, color, frame, surfaces);
    const uint32_t count = rnd(20);
    DrawCall call;
    call.state = &state;
    call.frame = frame;
    for (uint32_t i = 0; i < count; ++i) {
      check(session.draw(call) == DrawResult::kEdramMode, frame, "a draw with no EDRAM mode");
    }
    draws += count;
    resolve_target(session, width, height, address, frame, surfaces);
    ++resolves;

    HostSession::Picture picture;
    if (check(session.read_resolved(address, picture), frame, "the resolved texture is read back")) {
      check(picture.width == width && picture.height == height && picture.bytes_per_texel == 4, frame,
            "the picture has the surface's size");
      uint32_t bad = 0;
      for (uint32_t i = 0; i + 4 <= picture.texels.size(); i += 4) {
        for (int k = 0; k < 4; ++k) {
          if (picture.texels[i + k] != uint8_t(std::lround(color[k] * 255.0f))) ++bad;
        }
      }
      check(bad == 0, frame, "every texel has the color cleared");
    }
    HostSession::Picture nothing;
    check(!session.read_resolved(address + 0x1000, nothing), frame, "no texture where nothing was resolved");

    // The front buffer's view after the read back, which left the image a transfer source: copied texel by texel into
    // an image of the test in the frame's command buffer, after the frame's draws.
    HostSession::FrontBuffer front, again, none;
    backend::Image image;
    VkImageView view = VK_NULL_HANDLE;
    backend::Buffer back;
    bool recorded = false;
    if (check(session.front_buffer(address, front) && front.found && front.view != VK_NULL_HANDLE, frame,
              "the front buffer has a view")) {
      check(front.width == picture.width && front.height == picture.height && front.format == picture.format &&
                front.guest_format == 6 && front.guest_width == width && front.guest_height == height,
            frame, "the front buffer's size and formats are the resolve's");
      // Again in the same frame: the same view, no second barrier needed.
      check(session.front_buffer(address, again) && again.view == front.view, frame, "the front buffer again");
      VkCommandBuffer cmd = session.frame_commands();
      recorded = check(cmd != VK_NULL_HANDLE && record_view_copy(session, blitter, cmd, front, VK_NULL_HANDLE,
                                                                  VK_NULL_HANDLE, front.format, image, view, back),
                       frame, "the copy of the front buffer's view is recorded");
      ++fronts;
    }
    check(!session.front_buffer(address + 0x1000, none) && !none.found && none.view == VK_NULL_HANDLE, frame,
          "no front buffer where nothing was resolved");

    // The frame's submit waits for the semaphore the frame before signalled, and signals the other.
    backend::Queue::Wait wait;
    wait.semaphore = semaphores[(frame + 1) % 2];
    const uint64_t point = session.end_frame(frame ? &wait : nullptr, frame ? 1 : 0, &semaphores[frame % 2], 1);
    blitter.close(point);
    check(point > last_point, frame, "the frame submits with its wait and signal");
    last_point = point;
    // A wait for a signal that never came would keep the queue from passing the point: then the test stops here.
    if (point && !session.device().graphics.wait(point, kTimeout)) {
      std::printf("FAIL frame %u: the frame's submit did not pass (its wait was never signalled)\n", frame);
      std::_Exit(1);
    }
    if (recorded && point) {
      session.allocator().invalidate(back.memory);
      check(back.size == picture.texels.size() &&
                std::memcmp(back.data(), picture.texels.data(), picture.texels.size()) == 0,
            frame, "the front buffer's view equals what read_resolved read");
    }
    release_view_copy(session, image, view, back);
  }
  // A frame with nothing recorded still submits its wait (the last signal), so no semaphore stays signalled.
  {
    backend::Queue::Wait wait;
    wait.semaphore = semaphores[(frames + 1) % 2];
    const uint64_t point = frames ? session.end_frame(&wait, 1) : session.end_frame();
    check(!frames || point > last_point, frames, "an empty frame with a wait submits");
    if (point) last_point = point;
  }
  // The waits reach the frame's submit: one for a timeline semaphore the host signals later holds the frame back
  // until then.
  if (session.device().graphics.timeline && session.device().fn.vkSignalSemaphore) {
    const backend::Device& device = session.device();
    VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    info.pNext = &type;
    VkSemaphore timeline = VK_NULL_HANDLE;
    if (check(device.fn.vkCreateSemaphore(device.handle, &info, nullptr, &timeline) == VK_SUCCESS, frames,
              "a timeline semaphore")) {
      backend::Queue::Wait wait;
      wait.semaphore = timeline;
      wait.value = 1;
      const uint64_t point = session.end_frame(&wait, 1);
      check(point > last_point, frames, "a frame with a timeline wait submits");
      check(!session.device().graphics.wait(point, 50000000ull), frames, "the frame waits for the host's signal");
      VkSemaphoreSignalInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
      signal.semaphore = timeline;
      signal.value = 1;
      check(device.fn.vkSignalSemaphore(device.handle, &signal) == VK_SUCCESS, frames, "the host's signal");
      check(session.device().graphics.wait(point, kTimeout), frames, "the frame passes after the host's signal");
      device.fn.vkDestroySemaphore(device.handle, timeline, nullptr);
    }
  }
  session.device().wait_idle();
  for (VkSemaphore semaphore : semaphores) {
    if (semaphore) session.device().fn.vkDestroySemaphore(session.device().handle, semaphore, nullptr);
  }
  blitter.destroy();
  const HostSession::Stats& s = session.stats();
  check(s.frames == frames + 1 + (session.device().graphics.timeline ? 1 : 0), frames, "the frames counted");
  check(fronts == frames, frames, "a front buffer every frame");
  check(s.failed_submits == 0, frames, "no submit failed");
  check(s.draws == draws && s.results[uint32_t(DrawResult::kEdramMode)] == draws, frames, "the draws counted");
  check(s.clears == frames && s.resolves == resolves && s.resolve_copies == resolves, frames,
        "the clears and resolves counted");
  check(s.submits >= frames, frames, "a submit at least every frame");
  const uint32_t layer_errors = session.device().instance->errors.load();
  check(layer_errors == 0, frames, "no error from the layer or the driver");
  // run.py asks for the thread that makes the driver's calls (../../backend/calls.h) in its last run.
  const char* const calls = std::getenv("BF_RENDER_CALLS");
  const bool second = calls && calls[0] == '1' && session.device().graphics.timeline;
  const uint64_t by_thread = session.call_thread().stats().calls;
  check(session.call_thread().running() == second && (by_thread > frames * 10) == second, frames,
        "the driver's calls by a thread of their own");
  if (second) std::printf("the driver's calls: %llu by a thread of their own\n", (unsigned long long)by_thread);
  session.destroy();
  test_lost(set_path, index, memory);
  test_shadow_maps(set_path, index, memory, seed);
  test_given_maps(set_path, index, memory, seed);
  test_hook(set_path, index, memory, seed);
  test_window(set_path, index, seed, std::max<uint32_t>(frames / 5, 4));
  std::printf("test_session: %llu checks, %d failures\n", (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
