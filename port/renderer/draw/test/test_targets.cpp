// The test of the host render targets (task T-0041, item 2): our Targets on the real Vulkan backend.
//
// On the CPU: the surface words, the keys (the "as" formats share a target, the kinds do not), the formats with no
// host format, the size limit, the render scale's rounding, and the freeing of unused targets. On the GPU: a target
// of every color format and both depth formats, cleared inside a render pass of ours (with a gap between the color
// slots), moved to a copy and read back, every texel compared with the value cleared.
//
// Usage: test_targets [--device N]. Exit code 0 when every check passed.
#include "other_card.h"
#include "../src/targets.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace bf::render;
using namespace bf::render::draw;
using backend::Allocator;
using backend::Buffer;
using backend::CommandPool;
using backend::Device;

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

uint32_t size_word(uint32_t width, uint32_t height) { return (width - 1) << 18 | (height - 1) << 3; }

GuestSurface surface(uint32_t object, bool depth, uint32_t pitch, uint32_t msaa, uint32_t base, uint32_t format,
                     uint32_t width, uint32_t height) {
  return read_surface(object, depth, pitch | msaa << 16, base | format << 16, size_word(width, height));
}

void test_cpu(Targets& targets) {
  // The words.
  const GuestSurface s = read_surface(0x40001000, false, 1280 | 2 << 16, 0x123 | 7 << 16, size_word(1280, 720));
  expect(s.width == 1280 && s.height == 720, "surface size from bits 18 and 3");
  expect(s.pitch() == 1280 && s.msaa() == 2 && s.edram_base() == 0x123 && s.format() == 7, "surface fields");
  expect(!read_surface(0, false, 1, 1, 1), "no object, no surface");
  const GuestSurface big = read_surface(1, false, 0, 0, 0xFFFFFFFF);
  expect(big.width == 16384 && big.height == 32768, "the largest size the words hold");
  expect(targets.get(big) == nullptr, "a surface over 8192 is refused");

  // Keys and identity.
  Target* a = targets.get(surface(1, false, 1280, 0, 0, 2, 1280, 720));
  Target* b = targets.get(surface(2, false, 1280, 0, 0, 10, 1280, 720));  // k_2_10_10_10_AS_10_10_10_10
  expect(a && a == b, "an as format shares the target of its storage format");
  Target* c = targets.get(surface(3, false, 1280, 0, 0, 12, 1280, 720));  // k_2_10_10_10_FLOAT_AS_16_16_16_16
  Target* d = targets.get(surface(3, false, 1280, 0, 0, 3, 1280, 720));
  expect(c && c == d && c != a, "the float as format shares the float target");
  Target* e = targets.get(surface(4, false, 1280, 0, 0, 1, 1280, 720));  // gamma: its own storage format
  Target* f = targets.get(surface(4, false, 1280, 0, 0, 0, 1280, 720));
  expect(e && f && e != f, "gamma and linear 8888 are two targets, as NativeXRenderer keys them");
  expect(targets.get(surface(1, false, 1280, 0, 0, 2, 1280, 720), TargetKind::kFull) != a,
         "another kind is another target");
  // The two scales of a frame with a temporal upscaler: the same surface has a target of each, and "full" says whose
  // turn.
  targets.set_scales(RenderScale(), {3.0f, 3.0f});
  targets.set_full(true);
  Target* const whole = targets.get(surface(1, false, 1280, 0, 0, 2, 1280, 720));
  expect(whole && whole != a && whole->kind == TargetKind::kFull && whole->width == 3840 && whole->height == 2160,
         "behind the upscale a surface is of the full size");
  expect(targets.get_world(surface(1, false, 1280, 0, 0, 2, 1280, 720)) == a, "and the world's is still there");
  targets.set_full(false);
  expect(targets.get(surface(1, false, 1280, 0, 0, 2, 1280, 720)) == a, "the next frame has the world's again");
  expect(targets.get(surface(1, false, 1280, 1, 0, 2, 1280, 720)) != a, "the MSAA is in the key");
  expect(targets.get(surface(1, false, 1280, 0, 16, 2, 1280, 720)) != a, "the EDRAM base is in the key");
  expect(targets.get(surface(1, false, 640, 0, 0, 2, 1280, 720)) != a, "the pitch is in the key");
  expect(targets.get(surface(1, false, 1280, 0, 0, 2, 1280, 719)) != a, "the size is in the key");
  expect(targets.get(surface(9, false, 1280, 0, 0, 2, 1280, 720)) == a, "the object address is not in the key");
  for (uint32_t format : {8u, 9u, 11u, 13u}) {
    expect(targets.get(surface(5, false, 64, 0, 0, format, 64, 64)) == nullptr, "a color format with no host format");
    expect(targets.get(surface(5, false, 64, 0, 0, format, 64, 64)) == nullptr, "and again");
  }
  Target* z = targets.get(surface(6, true, 1280, 0, 0, 0, 1280, 720));
  Target* zf = targets.get(surface(6, true, 1280, 0, 0, 1, 1280, 720));
  expect(z && zf && z != zf && zf->depth_float24 && !z->depth_float24, "two depth formats, two targets");
  expect(zf->format == VK_FORMAT_D32_SFLOAT_S8_UINT, "D24FS8 is D32_SFLOAT_S8_UINT");
  expect(z->format == (targets.depth_unorm24() ? VK_FORMAT_D24_UNORM_S8_UINT : VK_FORMAT_D32_SFLOAT_S8_UINT),
         "D24S8 is D24_UNORM_S8_UINT where the device has it");
  expect(targets.get(surface(6, false, 1280, 0, 0, 0, 1280, 720)) != z, "depth is in the key");

  // The light of the particles: numbers and no picture (data_surface).
  const GuestSurface light = surface(7, false, 256, 0, 0, 7, 256, 32);
  expect(data_surface(light) && !data_surface(surface(7, true, 256, 0, 0, 7, 256, 32)) &&
             !data_surface(surface(7, false, 256, 0, 0, 3, 256, 32)) && !data_surface(surface(7, false, 256, 0, 0, 7, 256, 64)) &&
             !data_surface(surface(7, false, 512, 0, 0, 7, 512, 32)) && !data_surface(GuestSurface()),
         "256 x 32 of k_16_16_16_16_FLOAT is data, and nothing else");
  Target* n = targets.get(light);
  expect(n && n->kind == TargetKind::kData && targets.get(light, TargetKind::kFull) == n, "it is data whoever asks");

  // The format table (NativeXRenderer's HostColorFormat, read in its targets.cpp, in Vulkan's values).
  const VkFormat table[16] = {VK_FORMAT_R8G8B8A8_UNORM,      VK_FORMAT_R8G8B8A8_UNORM,      VK_FORMAT_R8G8B8A8_UNORM,
                              VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R16G16_SFLOAT,       VK_FORMAT_R16G16B16A16_SFLOAT,
                              VK_FORMAT_R16G16_SFLOAT,       VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_UNDEFINED,
                              VK_FORMAT_UNDEFINED,           VK_FORMAT_R8G8B8A8_UNORM,      VK_FORMAT_UNDEFINED,
                              VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_UNDEFINED,           VK_FORMAT_R32_SFLOAT,
                              VK_FORMAT_R32G32_SFLOAT};
  for (uint32_t i = 0; i < 16; ++i) expect(host_color_format(i) == table[i], "host color format");

  // The render scale.
  RenderScale scale{1.5f, 1.5f};
  expect(scale.host_width(1280) == 1920 && scale.host_height(720) == 1080, "scale 1.5 of 1280x720");
  expect(scale.host_x(1) == 2 && scale.host_x(3) == 5 && scale.host_x(0) == 0, "rounding of the scale");
  expect(scale.host_width(0) == 1, "a size is at least 1");
  bool touch = true;
  RenderScale odd{1.37f, 1.37f};
  for (int64_t g = 0; g < 2000 && touch; ++g) touch = odd.host_x(g) <= odd.host_x(g + 1);
  expect(touch, "edges keep their order at any scale");
}

struct Readback {
  Buffer buffer;
  VkDeviceSize size = 0;
};

uint16_t half(float v) {
  // Exact for the values used here (0, 0.25, 0.75, 1, 2, -1).
  uint32_t bits;
  std::memcpy(&bits, &v, 4);
  if (!(bits & 0x7FFFFFFF)) return uint16_t(bits >> 16);
  const uint32_t sign = bits >> 31, exponent = (bits >> 23) & 0xFF, mantissa = bits & 0x7FFFFF;
  return uint16_t(sign << 15 | (exponent - 112) << 10 | mantissa >> 13);
}

void test_gpu(Device& device, Allocator& allocator, Targets& targets) {
  const auto& fn = device.fn;
  CommandPool pool;
  expect(pool.create(device, device.graphics), "command pool");
  const uint32_t w = 37, h = 23;  // odd sizes
  uint32_t passes = 0, texels = 0;
  for (uint32_t format = 0; format < 16; ++format) {
    if (host_color_format(format) == VK_FORMAT_UNDEFINED) continue;
    Target* t0 = targets.get(surface(0x100, false, w, 0, 64 + format, format, w, h));
    Target* t2 = targets.get(surface(0x200, false, w, 0, 640 + format, format, w + 5, h + 3));
    Target* depth = targets.get(surface(0x300, true, w, 0, 1200, format & 1, w + 2, h + 1));
    expect(t0 && t2 && depth, "targets of every format");
    if (!t0 || !t2 || !depth) continue;
    VkCommandBuffer cmd = pool.begin();
    targets.use(cmd, *t0, TargetUse::kAttachment);
    targets.use(cmd, *t2, TargetUse::kAttachment);
    targets.use(cmd, *depth, TargetUse::kAttachment);
    Target* colors[4] = {t0, nullptr, t2, nullptr};
    const Targets::Pass pass = targets.pass(colors, depth);
    expect(pass.pass && pass.framebuffer, "render pass and framebuffer");
    expect(pass.width == w && pass.height == h, "the framebuffer is the smallest of the targets");
    const Targets::Pass again = targets.pass(colors, depth);
    expect(again.pass == pass.pass && again.framebuffer == pass.framebuffer, "passes and framebuffers are kept");
    VkRenderPassBeginInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rp.renderPass = pass.pass;
    rp.framebuffer = pass.framebuffer;
    rp.renderArea.extent = {pass.width, pass.height};
    fn.vkCmdBeginRenderPass(cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
    VkClearAttachment clears[3] = {};
    clears[0].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    clears[0].colorAttachment = 0;
    clears[0].clearValue.color.float32[0] = 0.25f;
    clears[0].clearValue.color.float32[1] = 0.75f;
    clears[0].clearValue.color.float32[2] = 1.0f;
    clears[0].clearValue.color.float32[3] = 2.0f;
    clears[1].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    clears[1].colorAttachment = 2;  // slot 2, after an empty slot
    clears[1].clearValue.color.float32[0] = -1.0f;
    clears[1].clearValue.color.float32[1] = 0.0f;
    clears[1].clearValue.color.float32[2] = 0.75f;
    clears[1].clearValue.color.float32[3] = 1.0f;
    clears[2].aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    clears[2].clearValue.depthStencil = {0.5f, 0x5A};
    VkClearRect rect{{{0, 0}, {pass.width, pass.height}}, 0, 1};
    fn.vkCmdClearAttachments(cmd, 3, clears, 1, &rect);
    fn.vkCmdEndRenderPass(cmd);
    ++passes;
    // Read back each target whole (the parts outside the pass are not compared).
    Target* list[3] = {t0, t2, depth};
    Readback back[4];
    for (int i = 0; i < 3; ++i) targets.use(cmd, *list[i], TargetUse::kTransferSource);
    for (int i = 0; i < 4; ++i) {
      Target* t = list[i < 3 ? i : 2];
      const VkImageAspectFlags aspect =
          i < 2 ? VK_IMAGE_ASPECT_COLOR_BIT : i == 2 ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_STENCIL_BIT;
      back[i].size = VkDeviceSize(t->width) * t->height * 16;
      expect(allocator.make_buffer(back[i].size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, backend::MemoryUse::kReadback,
                                   back[i].buffer),
             "readback buffer");
      VkBufferImageCopy region{};
      region.imageSubresource = {aspect, 0, 0, 1};
      region.imageExtent = {t->width, t->height, 1};
      fn.vkCmdCopyImageToBuffer(cmd, t->image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back[i].buffer.handle, 1,
                                &region);
    }
    VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr,
                            0, nullptr);
    const uint64_t point = pool.submit(cmd);
    expect(point && device.graphics.wait(point), "submit and wait");
    for (int i = 0; i < 4; ++i) allocator.invalidate(back[i].buffer.memory);

    const VkFormat vf = t0->format;
    const uint32_t texel = vf == VK_FORMAT_R8G8B8A8_UNORM        ? 4
                           : vf == VK_FORMAT_R16G16B16A16_SFLOAT ? 8
                           : vf == VK_FORMAT_R16G16_SFLOAT       ? 4
                           : vf == VK_FORMAT_R32_SFLOAT          ? 4
                                                                 : 8;
    auto want_color = [&](const float c[4], uint8_t* out) {
      if (vf == VK_FORMAT_R8G8B8A8_UNORM) {
        for (int k = 0; k < 4; ++k) {
          const float v = c[k] < 0 ? 0 : c[k] > 1 ? 1 : c[k];
          out[k] = uint8_t(std::lround(v * 255.0f));
        }
      } else if (vf == VK_FORMAT_R16G16B16A16_SFLOAT || vf == VK_FORMAT_R16G16_SFLOAT) {
        const int n = vf == VK_FORMAT_R16G16_SFLOAT ? 2 : 4;
        for (int k = 0; k < n; ++k) {
          const uint16_t v = half(c[k]);
          std::memcpy(out + 2 * k, &v, 2);
        }
      } else {
        const int n = vf == VK_FORMAT_R32_SFLOAT ? 1 : 2;
        std::memcpy(out, c, 4 * n);
      }
    };
    // No value halfway between two 8 bit steps: the device may round those either way (it rounded 127.5 down).
    const float c0[4] = {0.25f, 0.75f, 1.0f, 2.0f}, c2[4] = {-1.0f, 0.0f, 0.75f, 1.0f};
    uint8_t want0[16], want2[16];
    want_color(c0, want0);
    want_color(c2, want2);
    bool same0 = true, same2 = true, depth_ok = true, stencil_ok = true;
    for (uint32_t y = 0; y < pass.height; ++y) {
      for (uint32_t x = 0; x < pass.width; ++x) {
        same0 &= !std::memcmp(back[0].buffer.data() + (size_t(y) * t0->width + x) * texel, want0, texel);
        same2 &= !std::memcmp(back[1].buffer.data() + (size_t(y) * t2->width + x) * texel, want2, texel);
        uint32_t dv;
        std::memcpy(&dv, back[2].buffer.data() + (size_t(y) * depth->width + x) * 4, 4);
        if (depth->format == VK_FORMAT_D32_SFLOAT_S8_UINT) {
          float f;
          std::memcpy(&f, &dv, 4);
          depth_ok &= f == 0.5f;
        } else {
          const uint32_t u = dv & 0xFFFFFF;
          depth_ok &= u == 0x7FFFFF || u == 0x800000;
        }
        stencil_ok &= back[3].buffer.data()[size_t(y) * depth->width + x] == 0x5A;
        texels += 3;
      }
    }
    char what[96];
    if (!same0 || !same2) {
      const uint8_t* g0 = back[0].buffer.data();
      const uint8_t* g2 = back[1].buffer.data();
      std::printf("   format %u: slot 0 %02X %02X %02X %02X (want %02X %02X %02X %02X), slot 2 %02X %02X %02X %02X "
                  "(want %02X %02X %02X %02X)\n",
                  format, g0[0], g0[1], g0[2], g0[3], want0[0], want0[1], want0[2], want0[3], g2[0], g2[1], g2[2],
                  g2[3], want2[0], want2[1], want2[2], want2[3]);
    }
    std::snprintf(what, sizeof(what), "format %u: slot 0 holds its clear", format);
    expect(same0, what);
    std::snprintf(what, sizeof(what), "format %u: slot 2 holds its clear", format);
    expect(same2, what);
    expect(depth_ok, "the depth holds its clear");
    expect(stencil_ok, "the stencil holds its clear");
    for (int i = 0; i < 4; ++i) allocator.destroy(back[i].buffer);
    // A second use as attachments and as sampled images: barriers only, no failure.
    cmd = pool.begin();
    for (int i = 0; i < 3; ++i) targets.use(cmd, *list[i], TargetUse::kSampled);
    for (int i = 0; i < 3; ++i) targets.use(cmd, *list[i], TargetUse::kSampled);
    for (int i = 0; i < 3; ++i) targets.use(cmd, *list[i], TargetUse::kAttachment);
    const uint64_t p2 = pool.submit(cmd);
    expect(p2 && device.graphics.wait(p2), "second submit");
  }
  std::printf("gpu: %u render passes, %u texels compared, %zu targets\n", passes, texels, targets.count());

  // Unused targets are let go every 600 frames, and made again when asked for.
  Target* kept = targets.get(surface(0x400, false, 64, 0, 0, 0, 64, 64));
  const size_t before = targets.count();
  uint32_t gone = 0;
  for (int i = 0; i < 600; ++i) {
    targets.get(surface(0x400, false, 64, 0, 0, 0, 64, 64));  // asked for every frame
    gone += targets.end_frame(100, device.graphics, device.graphics.mark());
  }
  expect(gone > 0 && targets.count() < before, "unused targets let go at frame 600");
  expect(targets.get(surface(0x400, false, 64, 0, 0, 0, 64, 64)) == kept, "a target in use stays");
  Target* again = targets.get(surface(0x100, false, w, 0, 64, 0, w, h));
  expect(again != nullptr && again->created == targets.frame(), "a target let go is made again");
  std::printf("end_frame: %u let go of %zu\n", gone, before);
  pool.destroy();
}

}  // namespace

// A light target keeps the guest's size at any render scale; a picture of the same size does not.
void test_data_scale(Device& device, Allocator& allocator) {
  for (const RenderScale scale : {RenderScale{0.5f, 0.5f}, RenderScale{4.0f / 3, 4.0f / 3}, RenderScale{2.0f, 1.0f}}) {
    Targets targets;
    std::string error;
    if (!targets.create(device, allocator, scale, &error)) {
      expect(false, "targets of another scale");
      continue;
    }
    const Target* light = targets.get(surface(1, false, 256, 0, 0, 7, 256, 32));
    expect(light && light->width == 256 && light->height == 32 && light->scale.x == 1.0f && light->scale.y == 1.0f,
           "the particles' light has one texel for each particle");
    const Target* picture = targets.get(surface(2, false, 256, 0, 0, 3, 256, 32));
    expect(picture && picture->width == scale.host_width(256) && picture->height == scale.host_height(32),
           "a picture of that size follows the scale");
    targets.destroy();
  }
}

int main(int argc, char** argv) {
  int32_t index = -1;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--device") && i + 1 < argc) index = int32_t(std::atoi(argv[++i]));
  }
  backend::Instance instance;
  backend::InstanceConfig ic;
  other_card(ic);
  ic.application = "bf targets test";
  ic.surfaces = false;
  std::string error;
  if (!instance.create(ic, &error)) {
    std::printf("FAIL instance: %s\n", error.c_str());
    return 2;
  }
  Device device;
  backend::DeviceConfig dc;
  dc.index = index;
  if (!device.create(instance, dc, &error)) {
    std::printf("FAIL device: %s\n", error.c_str());
    return 2;
  }
  {
    Allocator allocator;
    expect(allocator.create(device), "allocator");
    Targets targets;
    expect(targets.create(device, allocator, RenderScale(), &error), "targets");
    std::printf("device: %s, D24_UNORM_S8_UINT %s\n", device.properties.deviceName,
                targets.depth_unorm24() ? "present" : "absent");
    test_cpu(targets);
    test_gpu(device, allocator, targets);
    test_data_scale(device, allocator);
    device.graphics.wait_idle();
    targets.destroy();
    allocator.destroy();
  }
  device.destroy();
  instance.destroy();
  std::printf("test_targets: %llu checks, %d failures\n", (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
