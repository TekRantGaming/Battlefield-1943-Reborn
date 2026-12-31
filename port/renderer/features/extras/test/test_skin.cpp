// The test of the weapon skins on our backend (task T-0214, row 22): the host rules against cases worked out from
// NativeXRenderer's lines by hand, and the passes on our own Vulkan device with no window, read back against models of
// NativeXRenderer's shaders (weapon_skin.cpp kStorm and kPS) written here in C++.
//
// - SkinView's choice of the colour texture and of the hands; WeaponSkinView's look at the texture; the wetness's cap.
// - The copies' rules: asked for at the first view, made at the next make, given from then; made again only after a
//   sixtieth of a second, only when drawn with in the last 2 frames, let go after 300 frames unused; at most 8; none
//   for the hands or without a skin.
// - The storm's host rules: the shots' heat, the strikes, the gun's frame, the magazine's charge, the constants.
// - On the GPU, the copy of a texture whose top half is grey metal and bottom half warm wood, drawn whole as
//   NativeXRenderer draws it, with the lightning's brightness 0: every texel as kPS has it. With 0.35: brighter, more
//   so the more the storm is stirred up, none above the cap. Copies made a frame apart are closer than copies made at
//   unrelated times.
// - The copy by the table of hashes (what the game gets) beside the whole one: 1024 texels wide as the Thompson's
//   texture is, and other sizes, at moments of a calm and of a stirred storm from the first second to the last of its
//   hour.
// - The table's windows for 20,000 random clocks and sizes: none over another, all of them in the table up to 2048
//   texels.
// - With the Khronos layer on when the PC has it: no message from it.
//
// Usage: test_skin [--no-validation] [--device N] [--time N] [--out FOLDER]
// --time: what a copy takes on the card in both ways, the least and the middle of N rounds in turn. --out: the pictures
// of the comparison.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../../../draw/test/other_card.h"
#include "../../bench/stamps.h"
#include "../skin.h"

using namespace bf::render::backend;
namespace ex = bf::render::features::extras;

namespace {

int g_checks = 0, g_failures = 0;

void expect(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::printf("FAIL %s\n", what.c_str());
  }
}

ex::SkinBinding binding(uint32_t fetch, uint32_t format, uint32_t w, uint32_t h) {
  uint32_t words[6] = {};
  words[1] = format | 0xABC00u;  // other bits of dword 1 set, which the format ignores
  words[2] = (w - 1) | ((h - 1) << 13) | (5u << 26);
  return ex::skin_binding(fetch, words);
}

void test_host() {
  {
    const ex::SkinBinding b = binding(7, ex::kSkinFormatDxt1, 1024, 512);
    expect(b.fetch_constant == 7 && b.format == 18 && b.width_minus_1 == 1023 && b.height_minus_1 == 511,
           "a binding's fields from its fetch constant");
  }
  {
    // A gun: a DXT1 colour map and a DXT5 relief map as large (the DXT5 is never the colour: run skinB2).
    const ex::SkinBinding b[] = {binding(0, ex::kSkinFormatDxt45, 1024, 1024), binding(1, ex::kSkinFormatDxt1, 1024, 1024),
                                 binding(2, ex::kSkinFormatDxt1, 256, 256)};
    const ex::SkinChoice c = ex::choose_skin_texture(b, 3);
    expect(c.colour == 1 && !c.hands, "a gun: the largest DXT1 is the colour");
  }
  {
    const ex::SkinBinding b[] = {binding(4, ex::kSkinFormatDxt1, 512, 512), binding(2, ex::kSkinFormatDxt1, 512, 512)};
    expect(ex::choose_skin_texture(b, 2).colour == 4, "equals: the highest numbered fetch constant");
    const ex::SkinBinding r[] = {binding(2, ex::kSkinFormatDxt1, 512, 512), binding(4, ex::kSkinFormatDxt1, 512, 512)};
    expect(ex::choose_skin_texture(r, 2).colour == 4, "equals in the other order: the same");
  }
  {
    const ex::SkinBinding b[] = {binding(1, ex::kSkinFormatDxt1, 128, 128), binding(2, 6, 1024, 1024)};
    expect(ex::choose_skin_texture(b, 2).colour == -1, "no DXT1 of 256 or more: none");
    const ex::SkinBinding w[] = {binding(1, ex::kSkinFormatDxt1, 256, 2048)};
    expect(ex::choose_skin_texture(w, 1).colour == 1, "256 across is enough, whatever the height");
  }
  {
    const ex::SkinBinding b[] = {binding(0, ex::kSkinFormatDxt1, 1024, 1024), binding(1, 6, 512, 256)};
    const ex::SkinChoice c = ex::choose_skin_texture(b, 2);
    expect(c.hands && c.colour == 0, "a 512 x 256 binding: the hands'");
    const ex::SkinBinding s[] = {binding(0, ex::kSkinFormatDxt1, 512, 512), binding(1, ex::kSkinFormatDxt1, 512, 512),
                                 binding(2, ex::kSkinFormatDxt1, 512, 512)};
    expect(ex::choose_skin_texture(s, 3).hands, "three DXT1 squares of 512: the hands'");
    expect(!ex::choose_skin_texture(s, 2).hands, "two are not");
  }
  {
    ex::SkinTexture t;
    t.view = VkImageView(uintptr_t(1));
    t.width = t.height = 256;
    t.format = ex::kSkinFormatDxt1;
    expect(ex::skin_takes(t), "a DXT1 of 256 is taken");
    t.format = ex::kSkinFormatDxt45;
    expect(ex::skin_takes(t), "a DXT5 is taken");
    t.format = 19;  // k_DXT2_3
    expect(!ex::skin_takes(t), "a DXT3 is not");
    t.format = ex::kSkinFormatDxt1;
    t.height = 255;
    expect(!ex::skin_takes(t), "under 256 high is not");
    t.height = 256, t.layers = 2;
    expect(!ex::skin_takes(t), "an array of two is not");
    t.layers = 1, t.two_d = false;
    expect(!ex::skin_takes(t), "a cube or 3D texture is not");
  }
  expect(ex::skin_most(0.0f) == 2.5f, "dry: 2.5");
  expect(ex::skin_most(0.08f) == 1.0f && ex::skin_most(1.0f) == 1.0f, "wet: white");
  expect(std::fabs(ex::skin_most(0.04f) - 1.75f) < 1e-6f, "half wet: half way");
}

// ---- Half floats ----

float half_to_float(uint16_t h) {
  const uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023;
  float v;
  if (e == 0) v = std::ldexp(float(m), -24);
  else if (e == 31) v = m ? NAN : INFINITY;
  else v = std::ldexp(float(m | 1024), int(e) - 25);
  return s ? -v : v;
}

// ---- The shaders' functions in C++, as GLSL computes them in floats ----

float fract(float x) { return x - std::floor(x); }
float mixf(float a, float b, float t) { return a + (b - a) * t; }
float smoothstep(float a, float b, float x) {
  const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

// A corner's hash, h21(i + o) for o 0 or 1 each way. The driver computes (i + o) * k as i * k + o * k (seen on the
// RTX 4070 Ti: with h21(i + o) as written, 59,708 values of the copy differ, at every cell's far corners; this way none).
// The same SPIR-V on the same driver does the same for NativeXRenderer.
float h21o(float ix, float iy, float ox, float oy) {
  float px = fract(ix * 123.34f + ox * 123.34f), py = fract(iy * 456.21f + oy * 456.21f);
  const float d = px * (px + 45.32f) + py * (py + 45.32f);
  px += d, py += d;
  return fract(px * py);
}
// The least distance of a noise's input from a cell's edge since it was set to 1, over the size of the input (at
// least 1): where the GPU's rounding can put the input in the next cell (test_copy).
float g_noise_edge = 1.0f;
float vnoise(float px, float py) {
  const float ix = std::floor(px), iy = std::floor(py), fx = fract(px), fy = fract(py);
  g_noise_edge = std::min(g_noise_edge, std::min(std::min(fx, 1.0f - fx), std::min(fy, 1.0f - fy)) /
                                            std::max(std::fabs(px) + std::fabs(py), 1.0f));
  const float ux = fx * fx * (3.0f - 2.0f * fx), uy = fy * fy * (3.0f - 2.0f * fy);
  return mixf(mixf(h21o(ix, iy, 0, 0), h21o(ix, iy, 1, 0), ux), mixf(h21o(ix, iy, 0, 1), h21o(ix, iy, 1, 1), ux), uy);
}

// ---- The GPU ----

struct Gpu {
  Device* device;
  Allocator* allocator;
  CommandPool* pool;
};

bool run(Gpu& g, VkCommandBuffer cmd) {
  const uint64_t point = g.pool->submit(cmd);
  return point && g.pool->queue().wait(point);
}

void image_barrier(Gpu& g, VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspects, uint32_t levels,
                   VkImageLayout from, VkImageLayout to, VkPipelineStageFlags src, VkAccessFlags src_access,
                   VkPipelineStageFlags dst, VkAccessFlags dst_access) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = src_access;
  b.dstAccessMask = dst_access;
  b.oldLayout = from;
  b.newLayout = to;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = image;
  b.subresourceRange = {aspects, 0, levels, 0, 1};
  g.device->fn.vkCmdPipelineBarrier(cmd, src, dst, 0, 0, nullptr, 0, nullptr, 1, &b);
}

struct TestImage {
  Image image;
  VkImageView view = VK_NULL_HANDLE, attachment = VK_NULL_HANDLE;
  uint32_t width = 0, height = 0, texel = 0;
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkImageAspectFlags aspects = VK_IMAGE_ASPECT_COLOR_BIT;
};

// An image filled from `texels` (rows top first), left in SHADER_READ_ONLY_OPTIMAL. `array`: its sampled view a 2D
// array, as the draw path's views are.
bool upload(Gpu& g, TestImage& t, uint32_t w, uint32_t h, VkFormat format, uint32_t texel, const void* texels,
            bool array, bool depth) {
  t.width = w, t.height = h, t.format = format, t.texel = texel;
  t.aspects = depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = format;
  info.extent = {w, h, 1};
  info.mipLevels = 1;
  info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
               (depth ? 0 : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
  if (!g.allocator->make_image(info, MemoryUse::kDevice, t.image)) return false;
  VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  vi.image = t.image.handle;
  vi.viewType = array ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
  vi.format = format;
  vi.subresourceRange = {t.aspects, 0, 1, 0, 1};
  if (g.device->fn.vkCreateImageView(g.device->handle, &vi, nullptr, &t.view) != VK_SUCCESS) return false;
  if (!depth) {
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    if (g.device->fn.vkCreateImageView(g.device->handle, &vi, nullptr, &t.attachment) != VK_SUCCESS) return false;
  }
  Buffer staging;
  const size_t bytes = size_t(w) * h * texel;
  if (!g.allocator->make_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, MemoryUse::kUpload, staging)) return false;
  std::memcpy(staging.data(), texels, bytes);
  g.allocator->flush(staging.memory);
  VkCommandBuffer cmd = g.pool->begin();
  image_barrier(g, cmd, t.image.handle, t.aspects, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  VkBufferImageCopy c{};
  c.imageSubresource = {t.aspects, 0, 0, 1};
  c.imageExtent = {w, h, 1};
  g.device->fn.vkCmdCopyBufferToImage(cmd, staging.handle, t.image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
  image_barrier(g, cmd, t.image.handle, t.aspects, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
  const bool ok = run(g, cmd);
  g.allocator->destroy(staging);
  return ok;
}

void free_image(Gpu& g, TestImage& t) {
  if (t.view) g.device->fn.vkDestroyImageView(g.device->handle, t.view, nullptr);
  if (t.attachment) g.device->fn.vkDestroyImageView(g.device->handle, t.attachment, nullptr);
  g.allocator->destroy(t.image);
  t = TestImage{};
}

// Level `level` of an RGBA16F image in SHADER_READ_ONLY_OPTIMAL read back as floats (the image left as it was).
std::vector<float> read_half(Gpu& g, VkImage image, uint32_t w, uint32_t h, uint32_t level) {
  w = std::max(1u, w >> level), h = std::max(1u, h >> level);
  Buffer back;
  const size_t bytes = size_t(w) * h * 8;
  if (!g.allocator->make_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::kReadback, back)) return {};
  VkCommandBuffer cmd = g.pool->begin();
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
  b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  b.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = image;
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, 1, 0, 1};
  g.device->fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                                    nullptr, 0, nullptr, 1, &b);
  VkBufferImageCopy c{};
  c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
  c.imageExtent = {w, h, 1};
  g.device->fn.vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back.handle, 1, &c);
  std::swap(b.oldLayout, b.newLayout);
  b.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  g.device->fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0,
                                    nullptr, 0, nullptr, 1, &b);
  std::vector<float> out;
  if (run(g, cmd)) {
    g.allocator->invalidate(back.memory);
    const uint16_t* h16 = reinterpret_cast<const uint16_t*>(back.data());
    out.resize(size_t(w) * h * 4);
    for (size_t i = 0; i < out.size(); ++i) out[i] = half_to_float(h16[i]);
  }
  g.allocator->destroy(back);
  return out;
}

constexpr uint32_t kTex = 256;
// The copy by the table beside the one drawn whole (test_table): the mean of the largest difference of each texel in
// levels of 255, the share of texels more than kTableOff levels apart (a step of the noise that falls between two
// other texels), and the share of texels that have none of the values round them in the whole copy.
constexpr double kTableMean = 0.03, kTableOff = 0.5, kTableShare = 0.004, kTableStrange = 0.0008;

void test_rules(Gpu& g) {
  ex::WeaponSkin skin;
  std::string error;
  expect(skin.create(*g.device, *g.allocator, &error), "the weapon skin made: " + error);
  std::vector<uint8_t> original(size_t(kTex) * kTex * 4);
  for (size_t i = 0; i < original.size(); ++i) original[i] = uint8_t(i * 7 % 251);
  TestImage gun;
  expect(upload(g, gun, kTex, kTex, VK_FORMAT_R8G8B8A8_UNORM, 4, original.data(), true, false), "the gun's texture");
  ex::SkinTexture t;
  t.view = gun.view;
  t.width = t.height = kTex;
  t.format = ex::kSkinFormatDxt1;

  expect(skin.view(t, false, 1, 1) == VK_NULL_HANDLE && skin.stats().asked == 1, "frame 1: asked for, not given");
  expect(skin.view(t, true, 1, 1) == VK_NULL_HANDLE, "the hands: never");
  expect(skin.view(t, false, 0, 1) == VK_NULL_HANDLE, "no skin: never");
  VkCommandBuffer cmd = g.pool->begin();
  expect(skin.make(cmd, 1, 1, 0.5, 0.0f), "frame 1: made");
  expect(!skin.make(cmd, 1, 1, 0.6, 0.0f), "frame 1 again: not made");
  expect(run(g, cmd), "the copy's pass ran");
  const VkImageView copy = skin.view(t, false, 1, 1);
  expect(copy != VK_NULL_HANDLE && copy != gun.view, "frame 1: the copy given");
  expect(skin.view(t, false, 2, 1) == VK_NULL_HANDLE, "another skin: not given until made with it");
  expect(skin.stats().created == 1 && skin.stats().made == 1, "one copy, made once");

  // Every level made (level 1 the mean of level 0's squares).
  uint32_t mips = 0;
  const VkImage image = skin.image_of(copy, mips);
  expect(image != VK_NULL_HANDLE && mips == 9, "the copy has every level (9 for 256)");
  if (image) {
    const std::vector<float> got = read_half(g, image, kTex, kTex, 0);
    expect(got.size() == size_t(kTex) * kTex * 4, "the copy read back");
    const std::vector<float> one = read_half(g, image, kTex, kTex, 1);
    double level = 0.0;
    for (uint32_t y = 0; y < kTex / 2 && !one.empty() && !got.empty(); ++y) {
      for (uint32_t x = 0; x < kTex / 2; ++x) {
        for (int i = 0; i < 4; ++i) {
          auto at = [&](uint32_t xx, uint32_t yy) { return double(got[(size_t(yy) * kTex + xx) * 4 + size_t(i)]); };
          const double mean =
              (at(2 * x, 2 * y) + at(2 * x + 1, 2 * y) + at(2 * x, 2 * y + 1) + at(2 * x + 1, 2 * y + 1)) / 4;
          level = std::max(level, std::fabs(double(one[(size_t(y) * (kTex / 2) + x) * 4 + size_t(i)]) - mean));
        }
      }
    }
    expect(!one.empty() && level < 0.002, "level 1 the mean of level 0 (a linear blit)");
  }

  cmd = g.pool->begin();
  expect(!skin.make(cmd, 2, 1, 0.515, 0.0f), "frame 2, 15 ms on: not made again");
  skin.view(t, false, 1, 3);
  expect(skin.make(cmd, 3, 1, 0.516, 0.0f), "frame 3, a sixtieth less a millisecond on: made again");
  expect(run(g, cmd), "the pass again");
  cmd = g.pool->begin();
  expect(!skin.make(cmd, 6, 1, 1.0, 0.0f) && skin.copies() == 1, "frame 6, not drawn with since 3: kept, not made");
  expect(!skin.make(cmd, 303, 1, 2.0, 0.0f) && skin.copies() == 1, "frame 303: still kept (303 is used + 300)");
  expect(!skin.make(cmd, 304, 1, 2.0, 0.0f) && skin.copies() == 0 && skin.stats().released == 1, "frame 304: let go");
  run(g, cmd);
  for (int i = 0; i < 4; ++i) skin.end_frame();

  // At most 8.
  ex::SkinTexture fake = t;
  for (uintptr_t i = 1; i <= 9; ++i) {
    fake.view = VkImageView(i);
    skin.view(fake, false, 1, 400);
  }
  expect(skin.copies() == 8 && skin.stats().full == 1, "at most 8 copies");
  cmd = g.pool->begin();
  expect(!skin.make(cmd, 800, 1, 3.0, 0.0f) && skin.copies() == 0, "let go again");
  run(g, cmd);
  for (int i = 0; i < 4; ++i) skin.end_frame();
  skin.destroy();
  free_image(g, gun);
}

// ---- The storm in time ----

// Level 0 of the first copy made of `gun` at `now` with this brightness, heat and wetness, by one program (`whole`) or
// by the table of hashes.
std::vector<float> made_at(Gpu& g, const ex::SkinTexture& t, double now, float bright, float heat, float wet,
                           bool whole = true) {
  ex::WeaponSkin skin;
  std::string error;
  if (!skin.create(*g.device, *g.allocator, &error)) return {};
  skin.set_bright(bright);
  skin.set_whole(whole);
  skin.view(t, false, 1, 10);
  VkCommandBuffer cmd = g.pool->begin();
  const bool made = skin.make(cmd, 10, 1, now, wet, heat);
  std::vector<float> got;
  if (run(g, cmd) && made) {
    uint32_t mips = 0;
    const VkImage image = skin.image_of(skin.view(t, false, 1, 10), mips);
    if (image) got = read_half(g, image, t.width, t.height, 0);
    expect(skin.stats().whole == (whole ? 1u : 0u), "the copy drawn the way that was asked for");
  }
  for (int i = 0; i < 4; ++i) skin.end_frame();
  skin.destroy();
  return got;
}

// The share of texels whose colour, clamped to 0 to 1 in levels of 255, is within 6 levels in every channel.
double within_6(const std::vector<float>& a, const std::vector<float>& b) {
  if (a.empty() || a.size() != b.size()) return 0.0;
  size_t count = 0;
  for (size_t i = 0; i + 3 < a.size(); i += 4) {
    bool ok = true;
    for (size_t k = 0; k < 3; ++k) {
      const float x = std::clamp(a[i + k], 0.0f, 1.0f) * 255.0f, y = std::clamp(b[i + k], 0.0f, 1.0f) * 255.0f;
      ok &= std::fabs(std::rint(x) - std::rint(y)) <= 6.0f;
    }
    count += ok;
  }
  return double(count) / double(a.size() / 4);
}

// What "as close as two of NativeXRenderer's runs" means for the storm, which changes with the time: in two runs the
// same frame is drawn at unrelated times (each clock starts when its run first wears the skin), so their copies are as
// far apart as copies made at unrelated times. Ours and NativeXRenderer's in one run are a frame apart at most.
void test_time(Gpu& g) {
  std::vector<uint8_t> grey(size_t(kTex) * kTex * 4, 120);
  TestImage gun;
  expect(upload(g, gun, kTex, kTex, VK_FORMAT_R8G8B8A8_UNORM, 4, grey.data(), true, false), "a grey texture");
  ex::SkinTexture t;
  t.view = gun.view;
  t.width = t.height = kTex;
  t.format = ex::kSkinFormatDxt45;
  const double at = 100.0;
  const std::vector<float> base = made_at(g, t, at, 0.35f, 0.3f, 0.0f);
  const double small_gaps[] = {0.002, 0.005, 1.0 / 60.0};
  const double large_gaps[] = {7.31, 23.9, 61.7, 140.2, 377.5, 902.1};
  double worst_close = 1.0, sum_apart = 0.0, most_apart = 0.0;
  for (double d : small_gaps) {
    const double w = within_6(base, made_at(g, t, at + d, 0.35f, 0.3f, 0.0f));
    std::printf("storm %.3f s apart: %.2f%% of texels within 6 levels\n", d, w * 100.0);
    worst_close = std::min(worst_close, w);
  }
  for (double d : large_gaps) {
    const double w = within_6(base, made_at(g, t, at + d, 0.35f, 0.3f, 0.0f));
    std::printf("storm %.2f s apart: %.2f%% of texels within 6 levels\n", d, w * 100.0);
    sum_apart += w;
    most_apart = std::max(most_apart, w);
  }
  const double mean_apart = sum_apart / double(std::size(large_gaps));
  std::printf("storm: a frame apart at worst %.2f%%, at unrelated times %.2f%% on average (most %.2f%%)\n",
              worst_close * 100.0, mean_apart * 100.0, most_apart * 100.0);
  expect(!base.empty() && worst_close > most_apart, "a frame apart closer than any two unrelated times");
  free_image(g, gun);
}

// ---- The storm (row 33) ----

// Strikes at four times, against a model of its lines written apart from skin.cpp (in Python, the hash in 32 bit
// words, the starts in doubles): the ages and seeds of the six bolts.
void test_storm() {
  struct Case {
    double now;
    float age[6], seed[6];
  };
  const Case cases[] = {
      {100.0, {5.232923f, -1.0f, 0.586536f, 5.452733f, 0.513831f, 1.190797f},
       {62.77025f, 0.0f, 78.16552f, 43.48246f, 52.03525f, 75.95834f}},
      {1234.567, {1.909885f, -1.0f, 0.029990f, -1.0f, 1.889638f, 6.852618f},
       {46.22541f, 0.0f, 73.64029f, 0.0f, 49.55923f, 86.01127f}},
      {3.0, {0.254277f, 4.044501f, 3.171497f, 2.794243f, 3.266362f, 5.151010f},
       {7.47300f, 1.55076f, 89.51491f, 78.08903f, 27.85113f, 61.70119f}},
      {47.3, {4.215425f, 7.462432f, 1.230640f, 6.703280f, 3.195447f, 0.637754f},
       {67.19471f, 63.27423f, 1.88706f, 67.88519f, 3.69914f, 90.51870f}},
  };
  for (const Case& c : cases) {
    float age[8], seed[8];
    ex::skin_strikes(c.now, -1.0f, age, seed);
    bool same = age[6] == -1.0f && age[7] == -1.0f && seed[6] == 0.0f && seed[7] == 0.0f;
    for (int i = 0; i < 6; ++i)
      same = same && std::fabs(age[i] - c.age[i]) < 2e-5f && std::fabs(seed[i] - c.seed[i]) < 2e-4f;
    expect(same, "Strikes at " + std::to_string(c.now) + " as the model has it");
  }
  {
    float age[8], seed[8];
    ex::skin_strikes(5.01, 0.3f, age, seed);
    expect(age[0] == 0.0f && age[5] == 0.0f && age[6] == -1.0f && seed[0] == 5.0f && seed[5] == 55.0f,
           "held: begun anew in the first 0.02 s of a second, seeds by the second");
    ex::skin_strikes(101.5, 0.3f, age, seed);
    expect(age[0] == 0.3f && age[4] == 0.3f && seed[1] == 14.0f, "held: at its age after that (101 mod 97 is 4)");
  }

  // The shots' heat.
  ex::SkinStorm storm;
  expect(storm.shot_heat(5e6) == 0.0f, "no shot: no heat");
  storm.shot(1e6);
  expect(std::fabs(storm.shot_heat(1e6) - 0.06f) < 1e-7f, "a shot adds 0.06");
  expect(std::fabs(storm.shot_heat(3.5e6) - 0.06f * std::exp(-1.0f)) < 1e-6f, "eased off by e in 2.5 s");
  expect(std::fabs(storm.shot_heat(0.5e6) - 0.06f) < 1e-7f, "before its shot: as at its shot");
  for (int i = 0; i < 20; ++i) storm.shot(1e6);
  expect(storm.shot_heat(1e6) == 1.0f, "at most 1");
  storm.shot(3.5e6);
  expect(std::fabs(storm.shot_heat(3.5e6) - (std::exp(-1.0f) + 0.06f)) < 1e-6f, "a shot adds to what is left");

  // The gun's frame: the body bone at (0, -1.2, 0.5), not turned; a projection that keeps the view's x, y and z (clip
  // x = 2 x, clip y = 3 y, clip w = z) with px 2 and py 3.
  ex::SkinStorm gun;
  const ex::SkinGunModel& thompson = ex::kSkinGuns[0];
  float bone[12] = {1, 0, 0, 0.0f, 0, 1, 0, -1.2f, 0, 0, 1, 0.5f};
  auto magazine_at = [&](float off_x, float (&m)[12]) {
    for (int i = 0; i < 12; ++i) m[i] = bone[i];
    m[3] += thompson.mag_rest[0] + off_x, m[7] += thompson.mag_rest[1], m[11] += thompson.mag_rest[2];
  };
  const float vp[16] = {2, 0, 0, 0, 0, 3, 0, 0, 0, 0, 1, -0.1f, 0, 0, 1, 0};
  float mag[12];
  magazine_at(0.0f, mag);
  expect(gun.body_bone() == 0 && gun.magazine_bone() == 4, "the Thompson's bones");
  float pts[20];
  expect(!gun.drawn_lately(1e6) && !gun.gun_points(1e6, pts), "no frame told: not drawn");
  gun.gun_frame(bone, mag, vp, 0.005f, 3.0f, nullptr, 10.0, 1e6);
  expect(!gun.drawn_lately(1e6), "px under 0.01: nothing taken");
  gun.gun_frame(bone, mag, vp, 2.0f, 3.0f, nullptr, 10.0, 1e6);
  expect(gun.drawn_lately(1.1e6) && !gun.drawn_lately(1.100001e6), "drawn lately: a tenth of a second");
  expect(gun.gun_points(1.05e6, pts), "the points given");
  auto close = [](float a, float b) { return std::fabs(a - b) < 1e-5f; };
  expect(close(pts[0], 0.0f) && close(pts[1], 0.026f) && close(pts[2], 0.646f) && pts[3] == 1.0f,
         "the back of the receiver in the view");
  expect(close(pts[4], 0.0f) && close(pts[5], 0.029f) && close(pts[6], 1.366f), "the muzzle");
  expect(close(pts[8], 0.0f) && close(pts[9], 1.0f) && close(pts[10], 0.0f), "the model's up");
  expect(close(pts[13], 0.0f) && close(pts[14], 0.945f) && close(pts[17], -0.175f) && close(pts[18], 0.945f),
         "the magazine's top and end");
  const double move[16] = {1, 0, 0, 0.1, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  gun.gun_frame(bone, mag, vp, 2.0f, 3.0f, move, 10.0, 1e6);
  expect(gun.gun_points(1e6, pts) && close(pts[0], 0.1f) && close(pts[4], 0.1f) && close(pts[9], 1.0f),
         "the Iron Sight's move moves the points");
  {
    float behind[12];
    for (int i = 0; i < 12; ++i) behind[i] = bone[i];
    behind[11] = -2.0f;
    float m2[12];
    for (int i = 0; i < 12; ++i) m2[i] = mag[i];
    m2[11] += -2.0f - 0.5f;
    ex::SkinStorm away;
    away.gun_frame(behind, m2, vp, 2.0f, 3.0f, nullptr, 10.0, 1e6);
    expect(away.drawn_lately(1e6) && !away.gun_points(1e6, pts), "the muzzle behind the eye: no points");
  }

  // A new magazine: out 5 cm, then back within 5 mm.
  expect(gun.charge_age(10.0) == -1.0f && !gun.magazine_out(), "no charge yet");
  magazine_at(0.03f, mag);
  gun.gun_frame(bone, mag, vp, 2.0f, 3.0f, nullptr, 11.0, 2e6);
  expect(!gun.magazine_out(), "3 cm off its place: not out");
  magazine_at(0.05f, mag);
  gun.gun_frame(bone, mag, vp, 2.0f, 3.0f, nullptr, 12.0, 3e6);
  expect(gun.magazine_out() && gun.charge_age(12.0) == -1.0f, "5 cm off: out, no charge");
  magazine_at(0.01f, mag);
  gun.gun_frame(bone, mag, vp, 2.0f, 3.0f, nullptr, 13.0, 4e6);
  expect(gun.magazine_out(), "1 cm off: still out");
  magazine_at(0.005f, mag);
  gun.gun_frame(bone, mag, vp, 2.0f, 3.0f, nullptr, 14.0, 5e6);
  expect(!gun.magazine_out() && gun.charge_age(14.5) == 0.5f, "back within 8 mm: in, its charge from then");
  expect(gun.charge_age(16.0) == -1.0f && gun.charge_age(15.99) > 1.98f, "the charge for 2 s");
  expect(close(gun.well_world()[0], 0.0f) && close(gun.well_world()[1], 0.0f) && close(gun.well_world()[2], 0.945f),
         "the magazine's well in the world");
  {
    float age[8], seed[8];
    ex::skin_strikes(14.5, -1.0f, age, seed);
    const float strike = age[5] >= 0.0f ? std::exp(-age[5] * 2.0f) : 0.0f;
    const float want = std::clamp(gun.shot_heat(5e6) + 0.7f * strike + std::exp(-0.5f * 1.5f), 0.0f, 1.0f);
    expect(close(gun.heat(14.5, 5e6), want) && gun.heat(14.5, 5e6) > 0.47f, "StormHeat with a new magazine");
    float k[12];
    gun.over_constants(k, 512.0f, 256.0f, 14.5, 5e6);
    expect(close(k[0], 14.5f) && close(k[1], want) && k[2] == 512.0f && k[3] == 256.0f && k[4] == 1.0f && k[5] == 0.0f &&
               close(k[10], 0.945f) && k[11] == 0.5f,
           "the mesh pass's constants");
  }
  // Another gun: nothing carried over.
  magazine_at(0.05f, mag);
  gun.gun_frame(bone, mag, vp, 2.0f, 3.0f, nullptr, 20.0, 6e6);
  expect(gun.magazine_out(), "out again");
  gun.set_magazine(1);
  expect(gun.body_bone() == 3 && gun.magazine_bone() == 2, "the Type 100's bones");
  const ex::SkinGunModel& type100 = ex::kSkinGuns[1];
  for (int i = 0; i < 12; ++i) mag[i] = bone[i];
  mag[3] += type100.mag_rest[0], mag[7] += type100.mag_rest[1], mag[11] += type100.mag_rest[2];
  gun.gun_frame(bone, mag, vp, 2.0f, 3.0f, nullptr, 21.0, 7e6);
  expect(!gun.magazine_out() && gun.charge_age(21.0) == -1.0f, "another gun at its rest: no charge");
}

// The copy pass's model: kPSHead, kStorm and kPS of weapon_skin.cpp with the lightning's
// brightness 0 (k.w), where the copy is the storm's dark body alone: mix(metal, gold, wood) capped at k2.x, its alpha
// how much is wood.
float fbm(float px, float py) {
  float s = 0.0f, a = 0.5f;
  for (int i = 0; i < 4; ++i) {
    s += a * vnoise(px, py);
    px = px * 2.03f + 17.1f, py = py * 2.03f + 9.2f;
    a *= 0.5f;
  }
  return s;
}
// StormAt's cloud and shade.
void storm_body(float u, float v, float sx, float sy, float t, float& cloud, float& shade) {
  const float px = u * sx / 1024.0f * 3.2f, py = v * sy / 1024.0f * 3.2f;
  const float wx = fbm(px * 0.7f + t * 0.020f, py * 0.7f + 3.1f) - 0.5f;
  const float wy = fbm(px * 0.7f + 8.7f, py * 0.7f + -t * 0.017f) - 0.5f;
  const float qx = px + wx * 1.6f + t * 0.012f, qy = py + wy * 1.6f + -t * 0.008f;
  const float q2x = px * 2.1f + wx * 2.4f + -t * 0.022f + 11.0f, q2y = py * 2.1f + wy * 2.4f + t * 0.015f + 11.0f;
  const float top = 1.0f - std::fabs(2.0f * fbm(q2x, q2y) - 1.0f);
  const float h = fbm(qx, qy) * 0.62f + top * 0.42f;
  cloud = smoothstep(0.40f, 0.80f, h);
  const float h_lit = fbm(qx + 0.07f, qy + 0.05f) * 0.62f +
                      (1.0f - std::fabs(2.0f * fbm(q2x + 0.147f, q2y + 0.105f) - 1.0f)) * 0.42f;
  shade = std::clamp(0.5f + (h - h_lit) * 5.0f, 0.0f, 1.0f);
}
float warmth(const float* c) { return (c[0] - c[2]) / (std::max(c[0], std::max(c[1], c[2])) + 0.03f); }

// A texture with its every level, each the rounded mean of the squares of the one before (RGBA8, rows top first).
struct Chain {
  uint32_t size = 0;
  std::vector<std::vector<uint8_t>> levels;
  // Level `level` at uv, bilinear, clamped (textureLod with a whole lod), in 0 to 1.
  void at(uint32_t level, float u, float v, float (&out)[4]) const {
    const uint32_t n = std::max(size >> level, 1u);
    const float x = u * float(n) - 0.5f, y = v * float(n) - 0.5f;
    const float x0 = std::floor(x), y0 = std::floor(y), fx = x - x0, fy = y - y0;
    auto texel = [&](float xx, float yy, int i) {
      const uint32_t cx = uint32_t(std::clamp(int(xx), 0, int(n) - 1)), cy = uint32_t(std::clamp(int(yy), 0, int(n) - 1));
      return float(levels[level][(size_t(cy) * n + cx) * 4 + size_t(i)]) / 255.0f;
    };
    for (int i = 0; i < 4; ++i)
      out[i] = (texel(x0, y0, i) * (1 - fx) + texel(x0 + 1, y0, i) * fx) * (1 - fy) +
               (texel(x0, y0 + 1, i) * (1 - fx) + texel(x0 + 1, y0 + 1, i) * fx) * fy;
  }
};

void storm_model(const Chain& gun, uint32_t x, uint32_t y, float t, float most, float (&out)[4]) {
  const float u = (float(x) + 0.5f) / float(gun.size), v = (float(y) + 0.5f) / float(gun.size);
  const float sx = float(gun.size), sy = float(gun.size);
  float c[4], c1[4], c4[4];
  for (int i = 0; i < 4; ++i) c[i] = float(gun.levels[0][(size_t(y) * gun.size + x) * 4 + size_t(i)]) / 255.0f;
  gun.at(1, u, v, c1);
  gun.at(4, u, v, c4);
  const float lum = c[0] * 0.299f + c[1] * 0.587f + c[2] * 0.114f;
  const float wood = smoothstep(0.24f, 0.38f, 0.6f * warmth(c4) + 0.4f * warmth(c1));
  const float lum4 = c4[0] * 0.299f + c4[1] * 0.587f + c4[2] * 0.114f;
  const float detail = std::clamp(lum / (lum4 + 0.02f), 0.0f, 2.0f);
  float cloud = 0.0f, shade = 0.0f;
  storm_body(u, v, sx, sy, t, cloud, shade);
  const float dark[3] = {0.010f, 0.013f, 0.022f}, lit[3] = {0.090f, 0.100f, 0.130f};
  const float brushed = vnoise(u * sx * 0.035f, v * sy * 0.9f) * 0.6f + vnoise(u * sx * 0.08f, v * sy * 2.3f) * 0.4f;
  float sheen = std::clamp(0.55f * detail + 0.55f * brushed - 0.25f, 0.0f, 1.0f);
  sheen = sheen * sheen * (3.0f - 2.0f * sheen);
  const float deep[3] = {0.33f, 0.19f, 0.035f}, pale[3] = {1.25f, 0.98f, 0.50f};
  for (int i = 0; i < 3; ++i) {
    const float sky = mixf(dark[i], lit[i], cloud * (0.25f + 0.75f * shade));
    const float metal = sky * (0.45f + 0.75f * detail) + 0.09f * std::pow(lum, 3.0f);
    const float gold = mixf(deep[i], pale[i], sheen) * (0.55f + 0.75f * lum4);
    out[i] = std::min(mixf(metal, gold, wood), most);
  }
  out[3] = wood;
}

// An RGBA8 texture with every level of `chain`, its sampled view a 2D array of one layer over every level (as the draw
// path's views are), left in SHADER_READ_ONLY_OPTIMAL.
bool upload_chain(Gpu& g, TestImage& t, const Chain& chain) {
  const uint32_t levels = uint32_t(chain.levels.size());
  t.width = t.height = chain.size, t.format = VK_FORMAT_R8G8B8A8_UNORM, t.texel = 4;
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = t.format;
  info.extent = {chain.size, chain.size, 1};
  info.mipLevels = levels;
  info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  if (!g.allocator->make_image(info, MemoryUse::kDevice, t.image)) return false;
  VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  vi.image = t.image.handle;
  vi.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
  vi.format = t.format;
  vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
  if (g.device->fn.vkCreateImageView(g.device->handle, &vi, nullptr, &t.view) != VK_SUCCESS) return false;
  size_t bytes = 0;
  for (const auto& l : chain.levels) bytes += l.size();
  Buffer staging;
  if (!g.allocator->make_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, MemoryUse::kUpload, staging)) return false;
  std::vector<VkBufferImageCopy> copies;
  size_t offset = 0;
  for (uint32_t l = 0; l < levels; ++l) {
    std::memcpy(static_cast<uint8_t*>(staging.data()) + offset, chain.levels[l].data(), chain.levels[l].size());
    VkBufferImageCopy c{};
    c.bufferOffset = offset;
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1};
    const uint32_t n = std::max(chain.size >> l, 1u);
    c.imageExtent = {n, n, 1};
    copies.push_back(c);
    offset += chain.levels[l].size();
  }
  g.allocator->flush(staging.memory);
  VkCommandBuffer cmd = g.pool->begin();
  image_barrier(g, cmd, t.image.handle, VK_IMAGE_ASPECT_COLOR_BIT, levels, VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  g.device->fn.vkCmdCopyBufferToImage(cmd, staging.handle, t.image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                      uint32_t(copies.size()), copies.data());
  image_barrier(g, cmd, t.image.handle, VK_IMAGE_ASPECT_COLOR_BIT, levels, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
  const bool ok = run(g, cmd);
  g.allocator->destroy(staging);
  return ok;
}

// The gun's texture: grey metal with a stamp and worn edges over warm wood with a grain, every level made.
Chain gun_chain(uint32_t size) {
  Chain chain;
  chain.size = size;
  chain.levels.emplace_back(size_t(size) * size * 4);
  for (uint32_t y = 0; y < size; ++y) {
    for (uint32_t x = 0; x < size; ++x) {
      uint8_t* p = &chain.levels[0][(size_t(y) * size + x) * 4];
      if (y < size / 2) {
        const bool stamp = x > 40 && x < 80 && y > 30 && y < 50, edge = (x % 64) < 3;
        const uint8_t grey = stamp ? 70 : edge ? 190 : uint8_t(120 + (x * 7 + y * 3) % 17);
        p[0] = grey, p[1] = grey, p[2] = uint8_t(grey + 4);
      } else {
        const uint32_t grain = (y * 5 + (x / 9) * 3) % 23;
        p[0] = uint8_t(140 + grain), p[1] = uint8_t(80 + grain / 2), p[2] = uint8_t(34 + grain / 4);
      }
      p[3] = 255;
    }
  }
  for (uint32_t n = size / 2; n >= 1; n /= 2) {
    const std::vector<uint8_t>& up = chain.levels.back();
    std::vector<uint8_t> level(size_t(n) * n * 4);
    for (uint32_t y = 0; y < n; ++y) {
      for (uint32_t x = 0; x < n; ++x) {
        for (int i = 0; i < 4; ++i) {
          auto at = [&](uint32_t xx, uint32_t yy) { return uint32_t(up[(size_t(yy) * n * 2 + xx) * 4 + size_t(i)]); };
          level[(size_t(y) * n + x) * 4 + size_t(i)] =
              uint8_t((at(2 * x, 2 * y) + at(2 * x + 1, 2 * y) + at(2 * x, 2 * y + 1) + at(2 * x + 1, 2 * y + 1) + 2) / 4);
        }
      }
    }
    chain.levels.push_back(std::move(level));
  }
  return chain;
}

void test_copy(Gpu& g) {
  const Chain chain = gun_chain(kTex);
  expect(chain.levels.size() == 9, "the gun's texture has 9 levels");
  TestImage tex;
  expect(upload_chain(g, tex, chain), "the gun's texture with its levels");
  ex::SkinTexture t;
  t.view = tex.view;
  t.width = t.height = kTex;
  t.format = ex::kSkinFormatDxt1;

  // The storm's body: the lightning's brightness 0, at a time of 100.25 s and with the heat 0.6 (which only moves the
  // lightning): every texel as the model has it, but where a noise's input is at a cell's edge.
  //
  // Why that one exception: on this driver a noise's corner hash h21(i + o) is i * k + o * k (above), so the noise
  // jumps a little at each cell's edge (the corner hashed from one side is not the one hashed from the other). kStorm
  // gives the noise inputs made by many sums (fbm's octaves, the warp), which the driver may fuse: one rounding apart
  // from the model's, an input at an edge falls on its other side. Seen: every texel over the limit had an input
  // within 8e-6 (of its size) of an edge, where 11.8% of all texels have one. NativeXRenderer's copy is the same SPIR-V
  // but for srcTex's type, so it jumps at the same texels on the same GPU.
  const double now = 100.25;
  const std::vector<float> body = made_at(g, t, now, 0.0f, 0.6f, 0.0f);
  expect(body.size() == size_t(kTex) * kTex * 4, "the storm's body read back");
  if (!body.empty()) {
    double worst = 0.0, wood_sum = 0.0, alpha_worst = 0.0;
    uint32_t over = 0, over_away = 0, at_edge = 0;
    for (uint32_t y = 0; y < kTex; ++y) {
      for (uint32_t x = 0; x < kTex; ++x) {
        float want[4];
        g_noise_edge = 1.0f;
        storm_model(chain, x, y, float(std::fmod(now, 3600.0)), 2.5f, want);
        const bool edge = g_noise_edge < 8e-6f;
        at_edge += edge ? 1 : 0;
        wood_sum += want[3];
        bool off = false;
        for (int i = 0; i < 4; ++i) {
          const double d = std::fabs(double(body[(size_t(y) * kTex + x) * 4 + size_t(i)]) - want[i]);
          if (i == 3) alpha_worst = std::max(alpha_worst, d);
          if (d > 0.002 + std::fabs(want[i]) / 1024.0) off = true;
          else worst = std::max(worst, d);
        }
        over += off ? 1 : 0;
        over_away += off && !edge ? 1 : 0;
      }
    }
    std::printf("copy: %u texels over the limit (%u not at a noise's edge; %u of all at one), elsewhere the "
                "largest difference from kPS %.5f, the alpha's %.5f, wood share %.3f\n",
                over, over_away, at_edge, worst, alpha_worst, wood_sum / (double(kTex) * kTex));
    expect(over_away == 0 && over * 1000 <= kTex * kTex,
           "the copy's storm body as kPS has it (metal a dark storm, wood gold), but at a noise's edges");
    expect(alpha_worst < 0.002, "its alpha the wood, from levels 1 and 4 of the gun's texture");
    expect(wood_sum / (double(kTex) * kTex) > 0.4 && wood_sum / (double(kTex) * kTex) < 0.6,
           "about half of it wood (the case tests both)");
  }

  // The lightning: at 0.35 with the heat 0 and 1. Texels brighter than the body, none above the cap, the alpha the
  // same; more stirred up, more lit.
  const std::vector<float> calm = made_at(g, t, now, 0.35f, 0.0f, 0.0f);
  const std::vector<float> stirred = made_at(g, t, now, 0.35f, 1.0f, 0.0f);
  const std::vector<float> wet = made_at(g, t, now, 0.35f, 1.0f, 1.0f);
  if (!body.empty() && !calm.empty() && !stirred.empty() && !wet.empty()) {
    double lit_calm = 0.0, lit_stirred = 0.0;
    float top = 0.0f, top_wet = 0.0f;
    bool alpha_same = true, never_darker = true;
    for (size_t i = 0; i < body.size(); i += 4) {
      for (int c = 0; c < 3; ++c) {
        lit_calm += calm[i + size_t(c)] - body[i + size_t(c)];
        lit_stirred += stirred[i + size_t(c)] - body[i + size_t(c)];
        never_darker = never_darker && calm[i + size_t(c)] >= body[i + size_t(c)] - 0.002f;
        top = std::max(top, stirred[i + size_t(c)]);
        top_wet = std::max(top_wet, wet[i + size_t(c)]);
      }
      alpha_same = alpha_same && calm[i + 3] == body[i + 3] && stirred[i + 3] == body[i + 3];
    }
    std::printf("copy: the lightning adds %.1f calm, %.1f stirred; brightest %.3f dry, %.3f wet\n", lit_calm,
                lit_stirred, top, top_wet);
    expect(lit_calm > 0.0 && never_darker, "the lightning in the colour: brighter, never darker");
    expect(lit_stirred > lit_calm * 1.2, "stirred up: more lightning");
    expect(top <= 2.5f + 0.002f && top_wet <= 1.0f + 0.001f, "none above the cap (2.5 dry, 1 wet)");
    expect(alpha_same, "the alpha (the wood) the same with the lightning");
  }
  free_image(g, tex);
}

// ---- The copy by the table of hashes ----

struct GunTexture {
  TestImage image;
  ex::SkinTexture texture;
  bool make(Gpu& g, uint32_t size) {
    if (!upload_chain(g, image, gun_chain(size))) return false;
    texture.view = image.view;
    texture.width = texture.height = size;
    texture.format = ex::kSkinFormatDxt1;
    return true;
  }
};

// The colours as an 8 bit picture that a person can look at (the storm is dark: its square root).
void write_picture(const std::string& path, const std::vector<float>& a, uint32_t size) {
  std::FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return;
  std::fprintf(f, "P6\n%u %u\n255\n", size, size);
  for (size_t i = 0; i < a.size(); i += 4) {
    for (size_t c = 0; c < 3; ++c)
      std::fputc(int(std::clamp(std::sqrt(std::max(a[i + c], 0.0f)), 0.0f, 1.0f) * 255.0f + 0.5f), f);
  }
  std::fclose(f);
}

void test_table(Gpu& g, const std::string& out) {
  uint32_t state = 7;
  auto random = [&state] { return state = state * 1664525u + 1013904223u, float(state >> 8) / float(1u << 24); };
  uint32_t over = 0, outside = 0, refused = 0, most_height = 0;
  for (int n = 0; n < 20000; ++n) {
    const uint32_t width = 256u << uint32_t(random() * 3.999f), height = 256u << uint32_t(random() * 3.999f);
    ex::SkinCells c;
    if (!ex::skin_cells(random() * 3600.0f, width, height, c)) {
      ++refused;
      continue;
    }
    most_height = std::max(most_height, c.height);
    for (uint32_t a = 0; a < ex::SkinCells::kWindows; ++a) {
      const int32_t* r = c.rect[a];
      outside += r[0] < 0 || r[1] < 0 || r[2] <= r[0] || r[3] <= r[1] || uint32_t(r[2]) > c.width ||
                 uint32_t(r[3]) > c.height;
      for (uint32_t b = 0; b < a; ++b) {
        const int32_t* q = c.rect[b];
        over += r[0] < q[2] && q[0] < r[2] && r[1] < q[3] && q[1] < r[3];
      }
    }
  }
  std::printf("the table's windows: %u refused, %u outside, %u over another; the highest table %u\n", refused, outside,
              over, most_height);
  expect(!refused && !outside && !over && most_height <= ex::SkinCells::kSize,
         "the table's windows stand side by side");
  ex::SkinCells huge;
  expect(!ex::skin_cells(0.0f, 8192, 8192, huge), "a texture too large for the table is told so");

  const struct { uint32_t size; double now; float heat; } moments[] = {
      {1024, 100.25, 0.0f}, {1024, 237.4, 0.3f},  {1024, 711.9, 0.0f},  {1024, 1800.1, 1.0f}, {1024, 2400.6, 0.6f},
      {1024, 3012.3, 1.0f}, {1024, 3599.0, 1.0f}, {1024, 5.0, 0.1f},    {256, 0.02, 1.0f},    {512, 1234.5, 0.5f},
      {2048, 3599.9, 1.0f}, {2048, 60.0, 0.2f},   {1024, 3589.3, 1.0f}, {1024, 42.0, 1.0f}};
  uint32_t strokes = 0;
  for (const auto& m : moments) {
    GunTexture gun;
    expect(gun.make(g, m.size), "a gun's texture");
    const std::vector<float> want = made_at(g, gun.texture, m.now, ex::kSkinBright, m.heat, 0.0f, true);
    const std::vector<float> got = made_at(g, gun.texture, m.now, ex::kSkinBright, m.heat, 0.0f, false);
    expect(!want.empty() && want.size() == got.size(), "both copies read back");
    if (want.empty() || want.size() != got.size()) continue;
    // In levels of 255, the largest difference of a texel's channels. A texel more than kTableOff apart is one that a
    // step of the noise goes through (h21o above) and that has the other side's colour: one of those round it in the
    // whole copy.
    double sum = 0.0, most = 0.0, brightest = 0.0;
    size_t differ = 0, strange = 0;
    bool alpha = true;
    for (size_t i = 0; i < want.size(); i += 4) {
      double d = 0.0;
      for (size_t c = 0; c < 3; ++c) {
        d = std::max(d, std::fabs(double(want[i + c]) - double(got[i + c])) * 255.0);
        brightest = std::max(brightest, double(want[i + c]));
      }
      alpha = alpha && want[i + 3] == got[i + 3];
      sum += d, most = std::max(most, d);
      if (d <= kTableOff) continue;
      ++differ;
      const uint32_t x = uint32_t(i / 4) % m.size, y = uint32_t(i / 4) / m.size;
      bool found = false;
      for (uint32_t v = y ? y - 1 : 0; v <= std::min(y + 1, m.size - 1) && !found; ++v) {
        for (uint32_t u = x ? x - 1 : 0; u <= std::min(x + 1, m.size - 1) && !found; ++u) {
          double off = 0.0;
          for (size_t c = 0; c < 3; ++c)
            off = std::max(off, std::fabs(double(want[(size_t(v) * m.size + u) * 4 + c]) - double(got[i + c])) * 255.0);
          found = off < 2.0;
        }
      }
      strange += !found;
    }
    const double texels = double(want.size() / 4), mean = sum / texels, share = double(differ) / texels;
    strokes += brightest > 0.5;
    std::printf("by the table, %u wide, %.2f s, heat %.1f: %.4f levels of 255 apart in the middle, %.4f%% of the "
                "texels more than %.1f, the most %.2f, %zu not as one beside them; the brightest %.2f\n", m.size, m.now,
                double(m.heat), mean, share * 100.0, kTableOff, most, strange, brightest);
    expect(alpha, "the wood is the same");
    expect(mean < kTableMean && share < kTableShare && double(strange) / texels < kTableStrange,
           "the copy by the table is the whole one, but at the noise's steps");
    if (!out.empty()) {
      const std::string name = out + "/" + std::to_string(m.size) + "_" + std::to_string(int(m.now));
      write_picture(name + "_whole.ppm", want, m.size);
      write_picture(name + "_table.ppm", got, m.size);
    }
    free_image(g, gun.image);
  }
  std::printf("%u of these moments have gold or a stroke brighter than half\n", strokes);
}

constexpr uint32_t kGunTexture = 1024;  // the Thompson's and the Type 100's colour textures

// What one copy with its levels takes on the card, both ways.
void time_it(Gpu& g, bf::render::features::Stamps& stamps, int rounds) {
  GunTexture gun;
  if (!gun.make(g, kGunTexture)) return;
  ex::WeaponSkin skins[2];
  std::vector<double> took[2], passes[2], ms;
  std::string error;
  for (int w = 0; w < 2; ++w) {
    if (!skins[w].create(*g.device, *g.allocator, &error)) return;
    skins[w].set_whole(w == 0);
  }
  stamps.set_on(true);
  for (int r = 0; r < rounds + 5; ++r) {
    for (int w = 0; w < 2; ++w) {
      const uint64_t frame = uint64_t(r) + 1;
      skins[w].view(gun.texture, false, 1, frame);
      stamps.reset(*g.pool);
      const VkCommandBuffer cmd = g.pool->begin();
      skins[w].make(cmd, frame, 1, 100.0 + double(r) / 59.0, 0.0f, 0.3f);
      run(g, cmd);
      stamps.read(ms);
      double all = 0.0, drawn = 0.0;
      for (size_t i = 0; i < ms.size(); ++i) {
        all += ms[i];
        if (i < stamps.pieces().size() && stamps.pieces()[i].kind == bf::render::features::Stamps::Kind::kPass)
          drawn += ms[i];
      }
      if (r >= 5) took[w].push_back(all), passes[w].push_back(drawn);
      skins[w].end_frame();
    }
  }
  for (int w = 0; w < 2; ++w) {
    for (auto* each : {&took[w], &passes[w]}) std::sort(each->begin(), each->end());
    std::printf("a copy of %u x %u, %s: the least %.4f ms, the middle %.4f ms; of it the storm %.4f and %.4f, the "
                "rest is the smaller levels\n", kGunTexture, kGunTexture, w ? "by the table" : "by one program",
                took[w].front(), took[w][took[w].size() / 2], passes[w].front(), passes[w][passes[w].size() / 2]);
  }
  g.device->wait_idle();
  for (auto& skin : skins) skin.destroy();
  free_image(g, gun.image);
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  bool validation = true;
  int32_t index = -1;
  int time = 0;
  std::string out;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--no-validation")) validation = false;
    else if (!std::strcmp(argv[i], "--device") && i + 1 < argc) index = int32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--time") && i + 1 < argc) time = std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--out") && i + 1 < argc) out = argv[++i];
  }
  test_host();
  test_storm();
  Instance instance;
  InstanceConfig ic;
  other_card(ic);
  ic.application = "bf weapon skin test";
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
    static bf::render::features::Stamps stamps;
    if (time && !stamps.create(device)) {
      std::printf("this card has no time stamps\n");
      return 1;
    }
    Allocator allocator;
    expect(allocator.create(device), "allocator");
    CommandPool pool;
    expect(pool.create(device, device.graphics), "command pool");
    Gpu g{&device, &allocator, &pool};
    if (time) {
      time_it(g, stamps, time);
      device.wait_idle();
      stamps.destroy();
      return 0;
    }
    test_rules(g);
    test_time(g);
    test_copy(g);
    test_table(g, out);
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
