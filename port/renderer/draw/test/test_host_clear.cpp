// The test of ClearF on the host (task T-0041, item 5, the clear half): record_clear on the real Vulkan backend.
//
// Random targets (every kind of host color format, both depth formats, random guest sizes, the render scales 1 and
// 1.5) are first cleared whole to one set of values, then cleared by random plans (rectangles partly or wholly
// outside the target, empty ones, color, depth and stencil alone or together, predicated clears, which are done only
// in the rounds of a tiled pass). Every texel read back must hold what a model of NativeXRenderer's rule says (the
// rectangle clipped to the guest size, each edge taken to host pixels as floor(edge * scale + 0.5)). The values are
// exact in each format. In every other round a pass over some of the targets begins and ends behind the clears, as one with
// draws would: it does those that wait in them (Targets::clear_later), and the copies back do the others.
//
// Usage: test_host_clear [--rounds N] [--seed N] [--device N]. Exit code 0 when every check passed.
#include "other_card.h"
#include "../src/host_clear.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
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

std::mt19937 g_rng;
uint32_t rnd(uint32_t n) { return n ? uint32_t(g_rng() % n) : 0; }
int32_t rnd_range(int32_t lo, int32_t hi) { return lo + int32_t(rnd(uint32_t(hi - lo + 1))); }

uint32_t size_word(uint32_t width, uint32_t height) { return (width - 1) << 18 | (height - 1) << 3; }
GuestSurface surface(uint32_t object, bool depth, uint32_t base, uint32_t format, uint32_t width, uint32_t height) {
  return read_surface(object, depth, width, base | format << 16, size_word(width, height));
}

float from_half(uint16_t h) {
  const uint32_t sign = h >> 15, exponent = (h >> 10) & 0x1F, mantissa = h & 0x3FF;
  float v = !exponent ? std::ldexp(float(mantissa), -24) : std::ldexp(float(mantissa | 0x400), int(exponent) - 25);
  if (exponent == 31) v = mantissa ? NAN : INFINITY;
  return sign ? -v : v;
}

// What one texel of a target holds in the model.
struct Value {
  float color[4];
  float z;
  uint8_t stencil;
};

// The model's host rectangle: clipped in guest pixels, each edge scaled with rounding to nearest.
bool model_rect(const Target& t, const ClearRect& r, int32_t out[4]) {
  const int32_t gw = int32_t(t.guest_width), gh = int32_t(t.guest_height);
  const int32_t x1 = std::min(std::max(r.x1, 0), gw), y1 = std::min(std::max(r.y1, 0), gh);
  const int32_t x2 = std::min(std::max(r.x2, x1), gw), y2 = std::min(std::max(r.y2, y1), gh);
  auto host = [](int32_t v, float s) { return int32_t(std::floor(double(v) * s + 0.5)); };
  out[0] = host(x1, t.scale.x);
  out[1] = host(y1, t.scale.y);
  out[2] = std::min(host(x2, t.scale.x), int32_t(t.width));
  out[3] = std::min(host(y2, t.scale.y), int32_t(t.height));
  return x2 > x1 && y2 > y1 && out[2] > out[0] && out[3] > out[1];
}

void model_clear(const Target& t, std::vector<Value>& texels, const ClearPlan& plan, const ClearRect& r, bool color,
                 bool depth, bool stencil) {
  int32_t h[4];
  if (!model_rect(t, r, h)) return;
  for (int32_t y = h[1]; y < h[3]; ++y) {
    for (int32_t x = h[0]; x < h[2]; ++x) {
      Value& v = texels[size_t(y) * t.width + x];
      if (color) std::memcpy(v.color, plan.color, sizeof(v.color));
      if (depth) v.z = plan.z;
      if (stencil) v.stencil = plan.stencil;
    }
  }
}

// Values exact in the format of the target.
void random_color(VkFormat format, float out[4]) {
  for (int k = 0; k < 4; ++k) {
    out[k] = format == VK_FORMAT_R8G8B8A8_UNORM            ? float(rnd(256)) / 255.0f
             : format == VK_FORMAT_R16G16B16A16_SFLOAT ||
                       format == VK_FORMAT_R16G16_SFLOAT   ? float(rnd_range(-8, 8)) * 0.25f
                                                           : float(rnd_range(-1000, 1000)) * 0.125f;
  }
}

uint32_t components(VkFormat f) {
  switch (f) {
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_R16G16B16A16_SFLOAT: return 4;
    case VK_FORMAT_R16G16_SFLOAT:
    case VK_FORMAT_R32G32_SFLOAT: return 2;
    default: return 1;
  }
}

uint32_t texel_bytes(VkFormat f) {
  switch (f) {
    case VK_FORMAT_R16G16B16A16_SFLOAT:
    case VK_FORMAT_R32G32_SFLOAT: return 8;
    default: return 4;
  }
}

float read_component(VkFormat f, const uint8_t* texel, uint32_t k) {
  if (f == VK_FORMAT_R8G8B8A8_UNORM) return float(texel[k]);  // compared as bytes
  if (f == VK_FORMAT_R16G16B16A16_SFLOAT || f == VK_FORMAT_R16G16_SFLOAT) {
    uint16_t h;
    std::memcpy(&h, texel + 2 * k, 2);
    return from_half(h);
  }
  float v;
  std::memcpy(&v, texel + 4 * k, 4);
  return v;
}

void run(Device& device, Allocator& allocator, Targets& targets, uint32_t rounds, ClearCounts& totals,
         uint64_t& compared) {
  const auto& fn = device.fn;
  CommandPool pool;
  expect(pool.create(device, device.graphics), "command pool");
  const uint32_t color_formats[] = {0, 4, 7, 14, 15};
  for (uint32_t round = 0; round < rounds; ++round) {
    ClearTargets bound;
    std::vector<Target*> list;
    const bool alike = rnd(2);  // all of one size, or each of its own
    const uint32_t width = 1 + rnd(40), height = 1 + rnd(40);
    const auto side = [&](uint32_t of_all) { return alike ? of_all : 1 + rnd(40); };
    for (uint32_t i = 0; i < 4; ++i) {
      if (rnd(3)) continue;
      const uint32_t format = color_formats[rnd(5)];
      const uint32_t w = side(width), h = side(height);
      Target* t = targets.get(surface(0x100 + i, false, 100 * i + format, format, w, h));
      bound.colors[i] = t;
      if (t && std::find(list.begin(), list.end(), t) == list.end()) list.push_back(t);
    }
    if (rnd(4)) {
      const uint32_t w = side(width), h = side(height);
      bound.depth = targets.get(surface(0x200, true, 900 + rnd(2), rnd(2), w, h));
      if (bound.depth) list.push_back(bound.depth);
    }
    if (list.empty()) continue;

    // The reset: every bound target whole.
    ClearPlan reset;
    for (float& c : reset.color) c = float(rnd(2));  // 0 or 1: exact in every format
    reset.z = float(rnd(9)) * 0.125f;
    reset.stencil = uint8_t(rnd(256));
    for (uint32_t i = 0; i < 4; ++i) {
      if (bound.colors[i]) reset.ops.push_back({int32_t(i), true, false, false, {-5, -5, 100, 100}});
    }
    if (bound.depth) reset.ops.push_back({-1, false, true, true, {0, 0, 100, 100}});

    // The random plan: one value set, exact in every bound format (the coarsest rule wins).
    ClearPlan plan;
    bool has8 = false, has16 = false;
    for (Target* t : list) {
      has8 |= t->format == VK_FORMAT_R8G8B8A8_UNORM;
      has16 |= t->format == VK_FORMAT_R16G16B16A16_SFLOAT || t->format == VK_FORMAT_R16G16_SFLOAT;
    }
    random_color(has8 ? VK_FORMAT_R8G8B8A8_UNORM : has16 ? VK_FORMAT_R16G16_SFLOAT : VK_FORMAT_R32_SFLOAT, plan.color);
    if (has8 && has16) {
      for (float& c : plan.color) c = float(rnd(2));  // steps of 1/255 are not exact in half floats
    }
    plan.z = float(rnd(9)) * 0.125f;
    plan.stencil = uint8_t(rnd(256));
    const uint32_t count = 1 + rnd(4);
    for (uint32_t n = 0; n < count; ++n) {
      ClearOp op;
      op.target = int32_t(rnd(5)) - 1;
      op.color = op.target >= 0 && rnd(4);
      op.depth = rnd(2);
      op.stencil = rnd(2);
      const int32_t x1 = rnd_range(-10, 45), y1 = rnd_range(-10, 45);
      op.rect = {x1, y1, x1 + rnd_range(-3, 40), y1 + rnd_range(-3, 40)};
      op.predicated = !rnd(10);
      plan.ops.push_back(op);
    }

    // Every other round the targets hold a tiled pass's whole picture: the predicated clears are done too.
    const bool tiled = rnd(2) != 0;
    VkCommandBuffer cmd = pool.begin();
    const ClearCounts a = record_clear(cmd, device, targets, reset, bound);
    const ClearCounts b = record_clear(cmd, device, targets, plan, bound, tiled);
    totals.cleared += b.cleared;
    totals.empty += b.empty;
    totals.no_target += b.no_target;
    totals.predicated += b.predicated;
    expect(a.cleared == reset.ops.size() && !a.no_target && !a.empty, "the reset clears every target");
    if (rnd(2)) {
      Target* of[5] = {bound.colors[0], bound.colors[1], bound.colors[2], bound.colors[3], bound.depth};
      for (Target*& t : of) t = rnd(3) ? t : nullptr;
      if (const Targets::Pass pass = targets.pass(of, of[4]); pass.framebuffer) {
        Targets::PassClears clears;
        const bool any = targets.take_clears(of, pass, clears);
        for (Target* t : of) {
          if (t) targets.use(cmd, *t, TargetUse::kAttachment);
        }
        VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        begin.renderPass = any ? clears.pass : pass.pass;
        begin.framebuffer = pass.framebuffer;
        begin.renderArea.extent = {pass.width, pass.height};
        begin.clearValueCount = clears.count;
        begin.pClearValues = clears.values;
        fn.vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
        fn.vkCmdEndRenderPass(cmd);
      }
    }

    // Read back each target: color, or depth and stencil.
    std::vector<Buffer> back(list.size() * 2);
    for (size_t i = 0; i < list.size(); ++i) {
      Target& t = *list[i];
      targets.use(cmd, t, TargetUse::kTransferSource);
      for (int part = 0; part < (t.depth ? 2 : 1); ++part) {
        Buffer& buffer = back[i * 2 + part];
        expect(allocator.make_buffer(VkDeviceSize(t.width) * t.height * 8, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                     backend::MemoryUse::kReadback, buffer),
               "readback buffer");
        VkBufferImageCopy region{};
        region.imageSubresource = {!t.depth ? VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT)
                                   : part   ? VkImageAspectFlags(VK_IMAGE_ASPECT_STENCIL_BIT)
                                            : VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT),
                                   0, 0, 1};
        region.imageExtent = {t.width, t.height, 1};
        fn.vkCmdCopyImageToBuffer(cmd, t.image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer.handle, 1,
                                  &region);
      }
    }
    VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr,
                            0, nullptr);
    const uint64_t point = pool.submit(cmd);
    expect(point && device.graphics.wait(point), "submit and wait");

    uint32_t bad = 0;
    for (size_t i = 0; i < list.size(); ++i) {
      Target& t = *list[i];
      std::vector<Value> texels(size_t(t.width) * t.height);
      // The model: the reset, then the plan's clears that reach this target, in order.
      for (const ClearPlan* p : {&reset, &plan}) {
        for (const ClearOp& op : p->ops) {
          if (op.predicated && !tiled) continue;
          if (op.color && op.target >= 0 && bound.colors[op.target] == &t) {
            model_clear(t, texels, *p, op.rect, true, false, false);
          }
          if ((op.depth || op.stencil) && bound.depth == &t) {
            model_clear(t, texels, *p, op.rect, false, op.depth, op.stencil);
          }
        }
      }
      allocator.invalidate(back[i * 2].memory);
      if (t.depth) allocator.invalidate(back[i * 2 + 1].memory);
      for (uint32_t y = 0; y < t.height; ++y) {
        for (uint32_t x = 0; x < t.width; ++x) {
          const Value& v = texels[size_t(y) * t.width + x];
          const size_t n = size_t(y) * t.width + x;
          if (!t.depth) {
            const uint8_t* texel = back[i * 2].data() + n * texel_bytes(t.format);
            for (uint32_t k = 0; k < components(t.format); ++k) {
              const float want =
                  t.format == VK_FORMAT_R8G8B8A8_UNORM ? std::nearbyint(v.color[k] * 255.0f) : v.color[k];
              const float got = read_component(t.format, texel, k);
              if (!(got == want)) {
                if (g_failures + bad < 12) {
                  std::printf("   round %u target %zu texel %u,%u component %u: %g, the model %g\n", round, i, x, y,
                              k, double(got), double(want));
                }
                ++bad;
              }
              ++compared;
            }
          } else {
            uint32_t word;
            std::memcpy(&word, back[i * 2].data() + n * 4, 4);
            if (t.format == VK_FORMAT_D32_SFLOAT_S8_UINT) {
              float z;
              std::memcpy(&z, &word, 4);
              bad += !(z == v.z);
            } else {
              const int64_t want = std::llround(double(v.z) * 16777215.0);
              const int64_t got = word & 0xFFFFFF;
              bad += got < want - 1 || got > want + 1;
            }
            bad += back[i * 2 + 1].data()[n] != v.stencil;
            compared += 2;
          }
        }
      }
    }
    char what[64];
    std::snprintf(what, sizeof(what), "round %u: every texel holds the model's value", round);
    expect(!bad, what);
    for (Buffer& buffer : back) {
      if (buffer.handle) allocator.destroy(buffer);
    }
  }
  pool.destroy();
}

}  // namespace

int main(int argc, char** argv) {
  int32_t index = -1;
  uint32_t rounds = 1000, seed = 1;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--device") && i + 1 < argc) index = int32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--rounds") && i + 1 < argc) rounds = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) seed = uint32_t(std::atoi(argv[++i]));
  }
  g_rng.seed(seed);
  backend::Instance instance;
  backend::InstanceConfig ic;
  other_card(ic);
  ic.application = "bf host clear test";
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
    for (float scale : {1.0f, 1.5f}) {
      Targets targets;
      expect(targets.create(device, allocator, RenderScale{scale, scale}, &error), "targets");
      ClearCounts totals;
      uint64_t compared = 0;
      run(device, allocator, targets, rounds, totals, compared);
      std::printf("scale %.1f, seed %u: %u rounds, %u clears, %u empty, %u without a target, %u predicated left, "
                  "%llu values compared\n",
                  double(scale), seed, rounds, totals.cleared, totals.empty, totals.no_target, totals.predicated,
                  (unsigned long long)compared);
      const Targets::ClearStats& clears = targets.clear_stats();
      std::printf("  of those of a whole target %llu were done by a pass over several, %llu by one of their own\n",
                  (unsigned long long)clears.with_draws, (unsigned long long)clears.alone);
      expect(!rounds || (clears.with_draws && clears.alone), "both ways were taken");
      device.graphics.wait_idle();
      targets.destroy();
    }
    allocator.destroy();
  }
  device.destroy();
  instance.destroy();
  std::printf("test_host_clear: %llu checks, %d failures\n", (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
