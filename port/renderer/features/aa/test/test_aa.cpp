// The test of the post antialiasing on our backend (task T-0211): every method of the 0.4.8 menu on our own Vulkan
// device with no window, on made up images, read back.
//
// - FXAA against a model of NativeXRenderer's FXAA pixel shader (aa.cpp kFxaaPS) written here in C++, with the
//   linear filter of the sampler done on the CPU: 99.9% of the values within 1 level, and at most 1 in 5,000 more
//   than 2 levels apart. The GPU's filter weights have fewer bits, so a pixel whose luma lies at one of the shader's
//   two tests (the edge threshold, lumaB against the range) can take the other branch there. This checks the pass as
//   drawn: the coordinates (the viewport flipped as DiligentCore flips it), rt_metrics, the sampler and the copy.
// - Every method (FXAA, SMAA Low to Ultra, CMAA 2 Low to Ultra): a flat image comes back unchanged; on an image with
//   hard edges some pixels change, each changed pixel lies within 2 pixels of an edge and between the lowest and the
//   highest of its 5 x 5 neighbourhood (the methods only blend neighbours); FXAA and CMAA 2 keep the alpha; the same
//   image twice gives the same result. CMAA 2 sums its blend items in the order its atomic counters hand them out,
//   which can change from run to run (in NativeXRenderer too): up to 1 value in 10,000 may differ there.
// - Two image sizes and formats one after the other, and a third size, so that a texture set is made again and the
//   old one freed after the frames (NativeXRenderer's D141), with the Khronos layer on when the PC has it.
//
// --reference FOLDER draws the picture of reference/runs.h with each method instead, writes what comes out and prints the
// card's time, as reference/reference.cpp does with NativeXRenderer's own passes.
//
// Usage: test_aa [--no-validation] [--device N] [--reference FOLDER]
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <vector>

#include "../../../draw/test/other_card.h"
#include "../aa.h"
#include "reference/runs.h"

using namespace bf::render::backend;
namespace aa = bf::render::features::aa;

namespace {

int g_checks = 0, g_failures = 0;

void expect(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::printf("FAIL %s\n", what.c_str());
  }
}

// An RGBA image in floats, rows top first.
struct Picture {
  uint32_t width = 0, height = 0;
  std::vector<float> rgba;
  float* at(uint32_t x, uint32_t y) { return &rgba[(size_t(y) * width + x) * 4]; }
  const float* at(uint32_t x, uint32_t y) const { return &rgba[(size_t(y) * width + x) * 4]; }
};

uint16_t to_half(float f) {
  uint32_t x;
  std::memcpy(&x, &f, 4);
  const uint32_t sign = (x >> 16) & 0x8000;
  int32_t exponent = int32_t((x >> 23) & 0xFF) - 127 + 15;
  uint32_t mantissa = x & 0x7FFFFF;
  if (exponent <= 0) return uint16_t(sign);  // the test's values are never that small but zero
  if (exponent >= 31) return uint16_t(sign | 0x7C00);
  // Round to nearest even.
  uint32_t half = sign | uint32_t(exponent) << 10 | mantissa >> 13;
  const uint32_t rest = mantissa & 0x1FFF;
  if (rest > 0x1000 || (rest == 0x1000 && (half & 1))) ++half;
  return uint16_t(half);
}

float from_half(uint16_t h) {
  const uint32_t sign = uint32_t(h & 0x8000) << 16;
  const uint32_t exponent = (h >> 10) & 0x1F, mantissa = h & 0x3FF;
  uint32_t x;
  if (exponent == 0) {
    float f = std::ldexp(float(mantissa), -24);
    return sign ? -f : f;
  }
  if (exponent == 31) {
    x = sign | 0x7F800000 | mantissa << 13;
  } else {
    x = sign | (exponent - 15 + 127) << 23 | mantissa << 13;
  }
  float f;
  std::memcpy(&f, &x, 4);
  return f;
}

// The values the image's format holds (what the GPU reads back from what was uploaded).
void quantize(Picture& p, VkFormat format) {
  for (float& v : p.rgba) {
    v = std::clamp(v, 0.0f, 1.0f);
    v = format == VK_FORMAT_R8G8B8A8_UNORM ? std::round(v * 255.0f) / 255.0f : from_half(to_half(v));
  }
}

float luma(const float* c) { return c[0] * 0.299f + c[1] * 0.587f + c[2] * 0.114f; }

// A background gradient with a rotated square, a disc, thin slanted lines and a noisy patch: hard edges of every
// direction. `flat`: one colour everywhere.
Picture made_up(uint32_t width, uint32_t height, uint32_t seed, bool flat) {
  Picture p{width, height, std::vector<float>(size_t(width) * height * 4)};
  std::mt19937 random(seed);
  std::uniform_real_distribution<float> unit(0.0f, 1.0f);
  const float cx = width * 0.3f, cy = height * 0.45f, side = height * 0.25f, angle = 0.35f;
  const float dx = width * 0.7f, dy = height * 0.5f, radius = height * 0.2f;
  for (uint32_t y = 0; y < height; ++y) {
    for (uint32_t x = 0; x < width; ++x) {
      float* c = p.at(x, y);
      if (flat) {
        c[0] = 0.4f, c[1] = 0.55f, c[2] = 0.25f, c[3] = 0.75f;
        continue;
      }
      c[0] = 0.2f + 0.3f * x / width;
      c[1] = 0.3f + 0.2f * y / height;
      c[2] = 0.5f;
      c[3] = 0.25f + 0.5f * ((x + y) & 1);
      const float rx = (x - cx) * std::cos(angle) + (y - cy) * std::sin(angle);
      const float ry = -(x - cx) * std::sin(angle) + (y - cy) * std::cos(angle);
      if (std::fabs(rx) < side && std::fabs(ry) < side) c[0] = 0.95f, c[1] = 0.9f, c[2] = 0.1f;
      if ((x - dx) * (x - dx) + (y - dy) * (y - dy) < radius * radius) c[0] = 0.05f, c[1] = 0.1f, c[2] = 0.8f;
      // Lines of slope 0.2 and 3, one pixel wide.
      if (std::fabs(float(y) - (0.2f * x + height * 0.1f)) < 0.5f) c[0] = c[1] = c[2] = 1.0f;
      if (std::fabs(float(x) - (float(y) / 3.0f + width * 0.55f)) < 0.5f) c[0] = c[1] = c[2] = 0.0f;
      if (x > width * 0.8f && y > height * 0.8f) c[0] = unit(random), c[1] = unit(random), c[2] = unit(random);
    }
  }
  return p;
}

// ---- The model of NativeXRenderer's FXAA (aa.cpp kFxaaPS), on the CPU ----

// textureLod with a linear filter, clamped to the edge, at uv.
void sample(const Picture& p, float u, float v, float out[4]) {
  const float x = u * p.width - 0.5f, y = v * p.height - 0.5f;
  const float x0 = std::floor(x), y0 = std::floor(y);
  const float fx = x - x0, fy = y - y0;
  auto clamp_x = [&](float t) { return uint32_t(std::clamp<int64_t>(int64_t(t), 0, int64_t(p.width) - 1)); };
  auto clamp_y = [&](float t) { return uint32_t(std::clamp<int64_t>(int64_t(t), 0, int64_t(p.height) - 1)); };
  const float* a = p.at(clamp_x(x0), clamp_y(y0));
  const float* b = p.at(clamp_x(x0 + 1), clamp_y(y0));
  const float* c = p.at(clamp_x(x0), clamp_y(y0 + 1));
  const float* d = p.at(clamp_x(x0 + 1), clamp_y(y0 + 1));
  for (int i = 0; i < 4; ++i) {
    out[i] = (a[i] * (1 - fx) + b[i] * fx) * (1 - fy) + (c[i] * (1 - fx) + d[i] * fx) * fy;
  }
}

Picture fxaa_model(const Picture& in) {
  Picture out = in;
  const float tx = 1.0f / in.width, ty = 1.0f / in.height;
  const float kEdgeThreshold = 0.166f, kEdgeThresholdMin = 0.0833f, kSpanMax = 8.0f, kDirReduceMul = 0.125f,
              kDirReduceMin = 1.0f / 128.0f;
  auto luma_at = [&](float u, float v) {
    float c[4];
    sample(in, u, v, c);
    return luma(c);
  };
  for (uint32_t y = 0; y < in.height; ++y) {
    for (uint32_t x = 0; x < in.width; ++x) {
      const float u = (x + 0.5f) / in.width, v = (y + 0.5f) / in.height;
      float m[4];
      sample(in, u, v, m);
      const float lm = luma(m);
      const float nw = luma_at(u - tx, v - ty), ne = luma_at(u + tx, v - ty);
      const float sw = luma_at(u - tx, v + ty), se = luma_at(u + tx, v + ty);
      const float lmin = std::min(lm, std::min(std::min(nw, ne), std::min(sw, se)));
      const float lmax = std::max(lm, std::max(std::max(nw, ne), std::max(sw, se)));
      float* o = out.at(x, y);
      o[0] = m[0], o[1] = m[1], o[2] = m[2], o[3] = m[3];
      if (!(lmax - lmin >= std::max(kEdgeThresholdMin, lmax * kEdgeThreshold))) continue;
      float dir_x = -((nw + ne) - (sw + se));
      float dir_y = (nw + sw) - (ne + se);
      const float reduce = std::max((nw + ne + sw + se) * (0.25f * kDirReduceMul), kDirReduceMin);
      const float rcp = 1.0f / (std::min(std::fabs(dir_x), std::fabs(dir_y)) + reduce);
      dir_x = std::clamp(dir_x * rcp, -kSpanMax, kSpanMax) * tx;
      dir_y = std::clamp(dir_y * rcp, -kSpanMax, kSpanMax) * ty;
      float a0[4], a1[4], b0[4], b1[4];
      sample(in, u + dir_x * (1.0f / 3.0f - 0.5f), v + dir_y * (1.0f / 3.0f - 0.5f), a0);
      sample(in, u + dir_x * (2.0f / 3.0f - 0.5f), v + dir_y * (2.0f / 3.0f - 0.5f), a1);
      sample(in, u - dir_x * 0.5f, v - dir_y * 0.5f, b0);
      sample(in, u + dir_x * 0.5f, v + dir_y * 0.5f, b1);
      float ra[3], rb[3];
      for (int i = 0; i < 3; ++i) {
        ra[i] = 0.5f * (a0[i] + a1[i]);
        rb[i] = ra[i] * 0.5f + 0.25f * (b0[i] + b1[i]);
      }
      const float lb = rb[0] * 0.299f + rb[1] * 0.587f + rb[2] * 0.114f;
      const float* r = (lb < lmin || lb > lmax) ? ra : rb;
      o[0] = r[0], o[1] = r[1], o[2] = r[2];
    }
  }
  return out;
}

// ---- The GPU side ----

struct Gpu {
  Device* device = nullptr;
  Allocator* allocator = nullptr;
  CommandPool* pool = nullptr;
};

// An image made as the resolve registry makes its textures (resolved_textures.cpp): sampled, an attachment, a copy's
// source and destination; its view of slice 0.
struct TestImage {
  Image image;
  VkImageView view = VK_NULL_HANDLE;
  aa::Image use;
};

bool make_image(Gpu& g, uint32_t width, uint32_t height, VkFormat format, TestImage& out) {
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = format;
  info.extent = {width, height, 1};
  info.mipLevels = 1;
  info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
               VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (!g.allocator->make_image(info, MemoryUse::kDevice, out.image)) return false;
  VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  v.image = out.image.handle;
  v.viewType = VK_IMAGE_VIEW_TYPE_2D;
  v.format = format;
  v.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (g.device->fn.vkCreateImageView(g.device->handle, &v, nullptr, &out.view) != VK_SUCCESS) return false;
  out.use = aa::Image{};
  out.use.image = out.image.handle;
  out.use.view = out.view;
  out.use.format = format;
  out.use.width = width;
  out.use.height = height;
  return true;
}

void free_image(Gpu& g, TestImage& t) {
  if (t.view) g.device->fn.vkDestroyImageView(g.device->handle, t.view, nullptr);
  if (t.image.handle) g.allocator->destroy(t.image);
  t = TestImage{};
}

uint32_t texel_bytes(VkFormat format) { return format == VK_FORMAT_R8G8B8A8_UNORM ? 4 : 8; }

void barrier(Gpu& g, VkCommandBuffer cmd, aa::Image& use, VkImageLayout layout, VkPipelineStageFlags stages,
             VkAccessFlags access) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = use.access;
  b.dstAccessMask = access;
  b.oldLayout = use.layout;
  b.newLayout = layout;
  b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = use.image;
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  g.device->fn.vkCmdPipelineBarrier(cmd, use.stages, stages, 0, 0, nullptr, 0, nullptr, 1, &b);
  use.layout = layout;
  use.stages = stages;
  use.access = access;
}

// Uploads `p` into the image (left as a transfer destination written, as a resolve's copy would leave a texture).
void upload(Gpu& g, VkCommandBuffer cmd, aa::Image& use, const Picture& p, Buffer& staging) {
  const uint32_t bytes = texel_bytes(use.format);
  g.allocator->make_buffer(VkDeviceSize(p.width) * p.height * bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                           MemoryUse::kUpload, staging);
  uint8_t* data = staging.data();
  for (size_t i = 0; i < p.rgba.size(); ++i) {
    if (bytes == 4) {
      data[i] = uint8_t(std::lround(p.rgba[i] * 255.0f));
    } else {
      const uint16_t h = to_half(p.rgba[i]);
      std::memcpy(data + i * 2, &h, 2);
    }
  }
  g.allocator->flush(staging.memory);
  barrier(g, cmd, use, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
          VK_ACCESS_TRANSFER_WRITE_BIT);
  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = {p.width, p.height, 1};
  g.device->fn.vkCmdCopyBufferToImage(cmd, staging.handle, use.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
}

void read_back(Gpu& g, VkCommandBuffer cmd, TestImage& t, Buffer& back) {
  const uint32_t bytes = texel_bytes(t.use.format);
  g.allocator->make_buffer(VkDeviceSize(t.use.width) * t.use.height * bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                           MemoryUse::kReadback, back);
  barrier(g, cmd, t.use, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
          VK_ACCESS_TRANSFER_READ_BIT);
  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = {t.use.width, t.use.height, 1};
  g.device->fn.vkCmdCopyImageToBuffer(cmd, t.use.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back.handle, 1, &region);
  VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  g.device->fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0,
                                    nullptr, 0, nullptr);
}

Picture picture_of(Gpu& g, const Buffer& back, uint32_t width, uint32_t height, VkFormat format) {
  g.allocator->invalidate(back.memory);
  Picture p{width, height, std::vector<float>(size_t(width) * height * 4)};
  const uint8_t* data = back.data();
  for (size_t i = 0; i < p.rgba.size(); ++i) {
    if (texel_bytes(format) == 4) {
      p.rgba[i] = data[i] / 255.0f;
    } else {
      uint16_t h;
      std::memcpy(&h, data + i * 2, 2);
      p.rgba[i] = from_half(h);
    }
  }
  return p;
}

// One application: upload, antialias, read back, wait. `without_copy`: the picture is put into the method's own input,
// as in the game, and the image has another picture before.
bool run_once(Gpu& g, aa::Antialiasing& method, const Picture& in, VkFormat format, Picture& out,
              bool without_copy = false) {
  TestImage t;
  if (!make_image(g, in.width, in.height, format, t)) return false;
  Buffer staging, old, back;
  VkCommandBuffer cmd = g.pool->begin();
  aa::Image* const input = without_copy ? method.input(in.width, in.height, format) : nullptr;
  if (input) upload(g, cmd, t.use, made_up(in.width, in.height, 11, false), old);
  upload(g, cmd, input ? *input : t.use, in, staging);
  const bool applied = without_copy ? input && method.apply_input(cmd, t.use) : method.apply(cmd, t.use);
  read_back(g, cmd, t, back);
  const uint64_t point = g.pool->submit(cmd);
  const bool done = point && g.pool->queue().wait(point);
  if (done) out = picture_of(g, back, in.width, in.height, format);
  method.frame_end();
  g.allocator->destroy(staging);
  if (old.handle) g.allocator->destroy(old);
  g.allocator->destroy(back);
  free_image(g, t);
  return applied && done;
}

float level(VkFormat format) { return format == VK_FORMAT_R8G8B8A8_UNORM ? 1.0f / 255.0f : 1.0f / 1024.0f; }

// The edge pixels: any 4 neighbour's luma differs by more than 0.04.
std::vector<uint8_t> near_edges(const Picture& p, int reach) {
  std::vector<uint8_t> edge(size_t(p.width) * p.height), close(edge.size());
  for (uint32_t y = 0; y < p.height; ++y) {
    for (uint32_t x = 0; x < p.width; ++x) {
      const float l = luma(p.at(x, y));
      bool e = false;
      if (x > 0) e |= std::fabs(l - luma(p.at(x - 1, y))) > 0.04f;
      if (x + 1 < p.width) e |= std::fabs(l - luma(p.at(x + 1, y))) > 0.04f;
      if (y > 0) e |= std::fabs(l - luma(p.at(x, y - 1))) > 0.04f;
      if (y + 1 < p.height) e |= std::fabs(l - luma(p.at(x, y + 1))) > 0.04f;
      edge[size_t(y) * p.width + x] = e;
    }
  }
  for (uint32_t y = 0; y < p.height; ++y) {
    for (uint32_t x = 0; x < p.width; ++x) {
      bool n = false;
      for (int j = -reach; j <= reach && !n; ++j) {
        for (int i = -reach; i <= reach && !n; ++i) {
          const int64_t xx = int64_t(x) + i, yy = int64_t(y) + j;
          if (xx >= 0 && yy >= 0 && xx < p.width && yy < p.height) n = edge[size_t(yy) * p.width + size_t(xx)];
        }
      }
      close[size_t(y) * p.width + x] = n;
    }
  }
  return close;
}

void test_fxaa_model(Gpu& g) {
  for (VkFormat format : {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R16G16B16A16_SFLOAT}) {
    aa::Antialiasing method;
    std::string error;
    expect(method.create(*g.device, *g.allocator, aa::parse_setting("fxaa"), &error), "fxaa: create " + error);
    Picture in = made_up(320, 180, 7, false);
    quantize(in, format);
    Picture out;
    expect(run_once(g, method, in, format, out), "fxaa: applied and read back");
    if (out.rgba.empty()) continue;
    Picture model = fxaa_model(in);
    quantize(model, format);
    const float one = level(format);
    size_t equal = 0, within1 = 0, over2 = 0;
    float largest = 0.0f;
    for (size_t i = 0; i < out.rgba.size(); ++i) {
      const float d = std::fabs(out.rgba[i] - model.rgba[i]) / one;
      largest = std::max(largest, d);
      equal += d < 0.5f;
      within1 += d < 1.5f;
      over2 += d > 2.5f;
    }
    const double n = double(out.rgba.size());
    std::printf("fxaa %s against the model: %.4f%% equal, %.4f%% within 1 level, %zu over 2, largest %.1f levels\n",
                format == VK_FORMAT_R8G8B8A8_UNORM ? "rgba8" : "rgba16f", 100.0 * equal / n, 100.0 * within1 / n,
                over2, largest);
    expect(over2 <= out.rgba.size() / 5000, "fxaa: at most 1 value in 5,000 over 2 levels from the model");
    expect(within1 / n > 0.999, "fxaa: 99.9% within 1 level of the model");
  }
}

void test_methods(Gpu& g) {
  const char* names[] = {"fxaa", "smaa_low", "smaa_medium", "smaa_high", "smaa_ultra",
                         "cmaa_low", "cmaa_medium", "cmaa", "cmaa_ultra"};
  for (const char* name : names) {
    for (VkFormat format : {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R16G16B16A16_SFLOAT}) {
      const std::string label = std::string(name) + (format == VK_FORMAT_R8G8B8A8_UNORM ? " rgba8" : " rgba16f");
      aa::Antialiasing method;
      std::string error;
      const aa::Setting setting = aa::parse_setting(name);
      expect(setting.known, label + ": a name of the menu");
      if (!method.create(*g.device, *g.allocator, setting, &error)) {
        expect(false, label + ": create: " + error);
        continue;
      }
      const float one = level(format);
      // A flat image: nothing changes.
      Picture flat = made_up(256, 144, 1, true);
      quantize(flat, format);
      Picture out;
      expect(run_once(g, method, flat, format, out), label + ": flat applied");
      bool same = out.rgba.size() == flat.rgba.size();
      for (size_t i = 0; same && i < out.rgba.size(); ++i) same = std::fabs(out.rgba[i] - flat.rgba[i]) < 0.5f * one;
      expect(same, label + ": a flat image is unchanged");
      // Edges.
      Picture in = made_up(320, 180, 3, false);
      quantize(in, format);
      Picture first, second;
      expect(run_once(g, method, in, format, first), label + ": applied");
      expect(run_once(g, method, in, format, second), label + ": applied again");
      if (first.rgba.empty() || second.rgba.empty()) continue;
      const bool fxaa = setting.mode == aa::Mode::kFxaa;
      const std::vector<uint8_t> by_edge = near_edges(in, 2);
      const int reach = fxaa ? 4 : 2;
      size_t changed = 0, away = 0, outside = 0, alpha = 0, differ = 0;
      for (uint32_t y = 0; y < in.height; ++y) {
        for (uint32_t x = 0; x < in.width; ++x) {
          const float* a = in.at(x, y);
          const float* b = first.at(x, y);
          const float* c = second.at(x, y);
          bool moved = false;
          for (int i = 0; i < 4; ++i) {
            differ += std::fabs(b[i] - c[i]) >= 0.5f * one;
          }
          for (int i = 0; i < 3; ++i) moved |= std::fabs(a[i] - b[i]) >= 0.5f * one;
          if (setting.mode != aa::Mode::kSmaa) alpha += std::fabs(a[3] - b[3]) >= 0.5f * one;
          if (!moved) continue;
          ++changed;
          if (!by_edge[size_t(y) * in.width + x]) ++away;
          for (int i = 0; i < 3; ++i) {
            float lo = 1e9f, hi = -1e9f;
            for (int j = -reach; j <= reach; ++j) {
              for (int k = -reach; k <= reach; ++k) {
                const int64_t xx = std::clamp<int64_t>(int64_t(x) + k, 0, in.width - 1);
                const int64_t yy = std::clamp<int64_t>(int64_t(y) + j, 0, in.height - 1);
                lo = std::min(lo, in.at(uint32_t(xx), uint32_t(yy))[i]);
                hi = std::max(hi, in.at(uint32_t(xx), uint32_t(yy))[i]);
              }
            }
            if (b[i] < lo - 1.5f * one || b[i] > hi + 1.5f * one) ++outside;
          }
        }
      }
      std::printf("%-20s changed %zu pixels, %zu away from edges, %zu values outside the neighbours, alpha changed %zu, "
                  "%zu values differ between two runs\n",
                  label.c_str(), changed, away, outside, alpha, differ);
      expect(changed > 100, label + ": edges are antialiased");
      expect(away == 0, label + ": only pixels near edges change");
      expect(outside == 0, label + ": every value is between its neighbours'");
      expect(alpha == 0, label + ": the alpha is kept");
      if (setting.mode == aa::Mode::kCmaa) {
        expect(differ <= first.rgba.size() / 10000, label + ": the same image gives the same result (CMAA 2: but for "
                                                            "at most 1 value in 10,000)");
      } else {
        expect(differ == 0, label + ": the same image gives the same result");
      }
      expect(method.stats().applied == 3, label + ": three applications counted");
      // Without the copy of the image, as in the game: the same picture, and in turn with the other way.
      for (int turn = 0; turn < 2; ++turn) {
        Picture direct, again;
        expect(run_once(g, method, in, format, direct, true), label + ": applied without a copy");
        expect(run_once(g, method, in, format, again), label + ": and with one after it");
        size_t apart = direct.rgba.size() == first.rgba.size() ? 0 : first.rgba.size();
        for (size_t i = 0; !apart && i < first.rgba.size(); ++i) {
          apart += std::fabs(first.rgba[i] - direct.rgba[i]) >= 0.5f * one;
        }
        expect(apart <= (setting.mode == aa::Mode::kCmaa ? first.rgba.size() / 10000 : 0),
               label + ": the same picture without a copy");
      }
      expect(method.stats().applied == 7 && method.stats().without_copy == 2, label + ": each way counted");
      expect(method.stats().sets_made == 2, label + ": both ways with the same textures");
    }
  }
}

// Sizes and formats changing: two sets kept, a third size makes the older again and frees it later.
void test_sets(Gpu& g) {
  for (const char* name : {"fxaa", "smaa", "cmaa"}) {
    aa::Antialiasing method;
    std::string error;
    expect(method.create(*g.device, *g.allocator, aa::parse_setting(name), &error), std::string(name) + ": create");
    const uint32_t sizes[4][2] = {{320, 180}, {200, 100}, {320, 180}, {128, 64}};
    for (const auto& size : sizes) {
      for (VkFormat format : {VK_FORMAT_R8G8B8A8_UNORM}) {
        Picture in = made_up(size[0], size[1], 5, false);
        quantize(in, format);
        Picture out;
        expect(run_once(g, method, in, format, out), std::string(name) + ": size " + std::to_string(size[0]));
      }
    }
    expect(method.stats().sets_made == 3, std::string(name) + ": three sets made for three sizes (D141)");
    for (int i = 0; i < 4; ++i) method.frame_end();
    g.device->wait_idle();
  }
}

// Our side of the comparison with NativeXRenderer's own passes: a fresh copy of the picture, then the passes between two
// timestamps, each written when all before it is done. The picture goes into the method's own input, as in the game, or
// with `copy` into the image, of which the method makes a copy, as NativeXRenderer's does.
void compare(Gpu& g, const std::string& folder, bool copy) {
  using namespace aa_reference;
  const auto& fn = g.device->fn;
  VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
  info.queryType = VK_QUERY_TYPE_TIMESTAMP;
  info.queryCount = 2;
  VkQueryPool queries = VK_NULL_HANDLE;
  fn.vkCreateQueryPool(g.device->handle, &info, nullptr, &queries);
  for (const aa_reference::Picture& shown : pictures(folder)) {
    const std::vector<uint64_t>& texels = shown.texels;
    const size_t bytes = texels.size() * 8;
    TestImage t, source;
    Buffer staging;
    expect(make_image(g, kWidth, kHeight, VK_FORMAT_R16G16B16A16_SFLOAT, t) &&
               make_image(g, kWidth, kHeight, VK_FORMAT_R16G16B16A16_SFLOAT, source) &&
               g.allocator->make_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, MemoryUse::kUpload, staging),
           "reference: the picture");
    std::memcpy(staging.data(), texels.data(), bytes);
    g.allocator->flush(staging.memory);
    {
      VkCommandBuffer cmd = g.pool->begin();
      barrier(g, cmd, source.use, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_TRANSFER_WRITE_BIT);
      VkBufferImageCopy region{};
      region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      region.imageExtent = {kWidth, kHeight, 1};
      fn.vkCmdCopyBufferToImage(cmd, staging.handle, source.use.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
      barrier(g, cmd, source.use, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_TRANSFER_READ_BIT);
      const uint64_t point = g.pool->submit(cmd);
      expect(point && g.pool->queue().wait(point), "reference: the picture on the card");
    }
    int number = -1;
    for (const char* name : kMethods) {
      const bool times = timed(++number);
      aa::Antialiasing method;
      std::string error;
      expect(method.create(*g.device, *g.allocator, aa::parse_setting(name), &error), std::string(name) + ": create " + error);
      std::vector<double> spent;
      for (uint32_t i = 0; i < (times ? kFrames : 1); ++i) {
        VkCommandBuffer cmd = g.pool->begin();
        fn.vkCmdResetQueryPool(cmd, queries, 0, 2);
        aa::Image* const input = copy ? nullptr : method.input(kWidth, kHeight, VK_FORMAT_R16G16B16A16_SFLOAT);
        aa::Image& first = input ? *input : t.use;
        barrier(g, cmd, first, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT);
        VkImageCopy region{};
        region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.extent = {kWidth, kHeight, 1};
        fn.vkCmdCopyImage(cmd, source.use.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, first.image,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        fn.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, queries, 0);
        const bool applied = input ? method.apply_input(cmd, t.use) : method.apply(cmd, t.use);
        fn.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, queries, 1);
        const uint64_t point = g.pool->submit(cmd);
        expect(applied && point && g.pool->queue().wait(point), std::string(name) + ": applied");
        uint64_t at[2] = {};
        fn.vkGetQueryPoolResults(g.device->handle, queries, 0, 2, sizeof(at), at, 8, VK_QUERY_RESULT_64_BIT);
        if (i > 5) spent.push_back(double(at[1] - at[0]) * g.device->properties.limits.timestampPeriod * 1e-6);
        method.frame_end();
      }
      if (times) std::printf("time %s %s %.4f\n", name, shown.name.c_str(), undisturbed(spent));
      Buffer back;
      VkCommandBuffer cmd = g.pool->begin();
      read_back(g, cmd, t, back);
      const uint64_t point = g.pool->submit(cmd);
      expect(point && g.pool->queue().wait(point), std::string(name) + ": read back");
      g.allocator->invalidate(back.memory);
      std::ofstream file(folder + "/ours_" + name + "_" + shown.name + ".bin", std::ios::binary);
      file.write(reinterpret_cast<const char*>(back.data()), std::streamsize(bytes));
      expect(bool(file), std::string(name) + ": its file");
      g.allocator->destroy(back);
    }
    g.device->wait_idle();
    g.allocator->destroy(staging);
    free_image(g, source);
    free_image(g, t);
  }
  fn.vkDestroyQueryPool(g.device->handle, queries, nullptr);
}

}  // namespace

int main(int argc, char** argv) {
  bool validation = true, copy = false;
  const char* folder = nullptr;
  int32_t index = -1;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--no-validation")) validation = false;
    else if (!std::strcmp(argv[i], "--copy")) copy = true;
    else if (!std::strcmp(argv[i], "--device") && i + 1 < argc) index = int32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--reference") && i + 1 < argc) folder = argv[++i];
  }
  Instance instance;
  InstanceConfig ic;
  other_card(ic);
  ic.application = "bf antialiasing test";
  ic.validation = validation;
  ic.debug_utils = true;
  ic.surfaces = false;
  std::string error;
  if (!instance.create(ic, &error)) {
    std::printf("FAIL instance: %s\n", error.c_str());
    return 2;
  }
  const uint32_t loaders = instance.warnings.load();  // the loader's, of a driver on this PC that does not start and is not used
  {
    Device device;
    DeviceConfig dc;
    dc.index = index;
    if (!device.create(instance, dc, &error)) {
      std::printf("FAIL device: %s\n", error.c_str());
      return 2;
    }
    std::printf("device: %s\n", device.properties.deviceName);
    Allocator allocator;
    expect(allocator.create(device), "allocator");
    CommandPool pool;
    expect(pool.create(device, device.graphics), "command pool");
    Gpu g{&device, &allocator, &pool};
    if (folder) {
      compare(g, folder, copy);
    } else {
      test_fxaa_model(g);
      test_methods(g);
      test_sets(g);
    }
    device.wait_idle();
  }
  if (instance.validation)
    std::printf("validation layer: on, %u warnings, %u errors\n", instance.warnings.load(), instance.errors.load());
  else
    std::printf("validation layer: %s\n", instance.validation_present ? "off" : "absent on this PC (not installed)");
  expect(instance.warnings.load() == loaders && instance.errors.load() == 0, "no message from the layer or the driver");
  std::printf("%s: %d checks, %d failed\n", g_failures ? "FAILED" : "PASSED", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
