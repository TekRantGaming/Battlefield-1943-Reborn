// The test of the overlay of Reborn 0.4.8.7's electric weapon skin on our backend (task T-0214, row 33): the host rules
// against values worked out from NativeXRenderer's lines by hand, and the passes on our own Vulkan device with no
// window, read back against models of NativeXRenderer's shaders (weapon_skin.cpp of 4b5b8a0f: kBloomExtractPS,
// kAnchorPS, kAreaVS, kBloomApplyPS, kFxCS) written here in C++, and the particles' and bolts' draws by what they must
// and must not touch.
//
// - AimNow, the step, WeaponSkinBloom's 60 constants (the strikes, the charge's flash, the frame's number, the night,
//   the magazine, the smoke's stretch, the gun's points and the quirk of points left by a muzzle behind the eye).
// - A made up mesh pass target (the storm's light on a gun shaped patch, its alpha 1 there) over a depth with the gun
//   35 cm away and the rest 10 m: the quarter (extract), the anchor (eased from its clear), the light and the bloom laid
//   over the gun's part of the picture with a new magazine's charge lighting the gun, and nothing outside kAreaVS's
//   triangle.
// - Three steps of the particles against the model (which are born, where, how they are carried round the gun).
// - The particles drawn: only near the gun, never where the picture is nearer than them, the picture's alpha kept.
// - The bolts: none unless NXR_SKIN_BOLTS (mg.w); with it and a strike, light near the strike's path only.
// - draw(): the constants of the frame as overlay_constants gives them, the step, the particles only while the gun is
//   drawn lately.
//
// Usage: test_overlay [--no-validation] [--device N] [--time N]
// --time: what each pass takes on the card at four sizes of the picture, the least and the middle of N frames, with the
// Thompson where a player holds it and its smoke all out.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../../../draw/test/other_card.h"
#include "../../bench/stamps.h"
#include "../overlay.h"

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

bool close(float a, float b, float tolerance = 1e-6f) { return std::fabs(a - b) <= tolerance; }

// ---- Half floats ----

float half_to_float(uint16_t h) {
  const uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023;
  float v;
  if (e == 0) v = std::ldexp(float(m), -24);
  else if (e == 31) v = m ? NAN : INFINITY;
  else v = std::ldexp(float(m | 1024), int(e) - 25);
  return s ? -v : v;
}

uint16_t float_to_half(float f) {
  // Round to nearest for the values of this test (normal, no overflow).
  if (f == 0.0f) return 0;
  const uint16_t sign = f < 0 ? 0x8000 : 0;
  f = std::fabs(f);
  int e;
  const float m = std::frexp(f, &e);
  int he = e + 14;
  if (he <= 0) return uint16_t(sign | uint16_t(std::lround(std::ldexp(f, 24))));
  uint32_t mant = uint32_t(std::lround(std::ldexp(m, 11))) - 1024;
  if (mant == 1024) mant = 0, ++he;
  return uint16_t(sign | (he << 10) | mant);
}
float as_half(float f) { return half_to_float(float_to_half(f)); }

// ---- Vectors as GLSL has them ----

struct V3 {
  float x = 0, y = 0, z = 0;
};
V3 v3(float x, float y, float z) { return V3{x, y, z}; }
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
float length(V3 a) { return std::sqrt(dot(a, a)); }
V3 normalize(V3 a) { return a * (1.0f / length(a)); }
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float fract(float x) { return x - std::floor(x); }
float mixf(float a, float b, float t) { return a + (b - a) * t; }

// kVortex's Gun from the gun's own points (gun_back.w 1).
struct Gun {
  V3 mid, axis, up, side, mag;
  float half_len = 0;
};
Gun gun_frame(const float (&k)[ex::kOverlayConstants]) {
  const V3 back = v3(k[36], k[37], k[38]), muzzle = v3(k[40], k[41], k[42]), up = v3(k[44], k[45], k[46]);
  const V3 top = v3(k[48], k[49], k[50]), end = v3(k[52], k[53], k[54]);
  Gun g;
  const V3 along = muzzle - back;
  g.mid = (muzzle + back) * 0.5f;
  g.half_len = std::max(0.5f * length(along), 0.05f);
  g.axis = normalize(along);
  g.up = normalize(up - g.axis * dot(up, g.axis));
  g.side = cross(g.axis, g.up);
  g.mag = normalize(end - top + v3(1e-6f, 1e-6f, 1e-6f));
  return g;
}

// kVortex's kShape and GunReach.
const float kShape[24][4] = {
    {0.036f, 0.038f, 0.021f, 0.021f}, {0.036f, 0.038f, 0.019f, 0.019f}, {0.031f, 0.038f, 0.018f, 0.026f},
    {0.025f, 0.038f, 0.016f, 0.021f}, {0.018f, 0.038f, 0.020f, 0.021f}, {0.018f, 0.038f, 0.020f, 0.021f},
    {0.018f, 0.038f, 0.026f, 0.026f}, {0.016f, 0.026f, 0.024f, 0.023f}, {0.013f, 0.014f, 0.012f, 0.012f},
    {0.013f, 0.020f, 0.016f, 0.016f}, {0.022f, 0.030f, 0.017f, 0.017f}, {0.020f, 0.015f, 0.016f, 0.016f},
    {0.025f, 0.038f, 0.018f, 0.024f}, {0.019f, 0.038f, 0.024f, 0.024f}, {0.014f, 0.036f, 0.017f, 0.018f},
    {0.012f, 0.034f, 0.015f, 0.016f}, {0.012f, 0.036f, 0.016f, 0.018f}, {0.012f, 0.038f, 0.020f, 0.030f},
    {0.020f, 0.038f, 0.025f, 0.038f}, {0.013f, 0.038f, 0.021f, 0.038f}, {0.012f, 0.038f, 0.014f, 0.038f},
    {0.012f, 0.038f, 0.012f, 0.030f}, {0.020f, 0.038f, 0.013f, 0.014f}, {0.012f, 0.036f, 0.013f, 0.014f}};
float gun_reach(const float (&k)[ex::kOverlayConstants], float part, float angle) {
  const float at = std::clamp(part, 0.0f, 0.999f) * 11.0f;
  const int first = int(at) + (k[56] > 0.5f ? 12 : 0);
  float shape[4];
  for (int i = 0; i < 4; ++i) shape[i] = mixf(kShape[first][i], kShape[first + 1][i], fract(at));
  const float c = std::cos(angle), s = std::sin(angle);
  const float tall = c > 0.0f ? shape[0] : shape[1], wide = s > 0.0f ? shape[2] : shape[3];
  return 1.0f / std::sqrt(c * c / (tall * tall) + s * s / (wide * wide));
}

// ---- The host rules ----

void test_host() {
  expect(ex::overlay_aim(0.0f) == 0.0f && ex::overlay_aim(0.05f) == 0.0f && ex::overlay_aim(0.5f) == 1.0f &&
             ex::overlay_aim(1.0f) == 1.0f,
         "AimNow: nothing to 0.05, all from 0.5");
  expect(close(ex::overlay_aim(0.275f), 0.5f, 1e-6f), "AimNow: half way, eased (smoothstep)");
  expect(close(ex::overlay_step(-1.0, 5.0), 1.0f / 60.0f) && close(ex::overlay_step(5.0, 5.0001), 0.001f) &&
             close(ex::overlay_step(5.0, 5.02), 0.02f) && close(ex::overlay_step(5.0, 6.0), 0.05f),
         "the step: a sixtieth the first time, then 1 ms to 50 ms");

  ex::OverlaySettings s;
  ex::OverlayInputs in;
  in.width = 1280, in.height = 717, in.depth_width = 1920, in.depth_height = 1080;
  in.px = 1.5f, in.py = 2.0f, in.dark = 0.5f, in.ads = 0.275f;
  ex::SkinStorm storm;
  float k[ex::kOverlayConstants];
  const double clock = 3605.25;
  expect(!ex::overlay_constants(k, in, storm, clock, 1e6, 1.0f / 60.0f, 1, s), "no gun frame: no points");
  expect(k[0] == 1280.0f && k[1] == 717.0f && k[2] == 1920.0f && k[3] == 1080.0f && k[4] == 320.0f &&
             k[5] == 180.0f && k[6] == 0.5f && k[7] == 0.0f,
         "the sizes (the quarter rounded up), the strength, no developer's view");
  expect(close(k[8], 5.25f, 1e-4f) && k[9] == 1.0f && close(k[10], 1.0f - std::exp(-14.0f / 60.0f)) &&
             k[11] == 0.5f,
         "the clock modulo an hour, the storm shown, the anchor's ease, the dark");
  expect(close(k[14], float(0x3779B1u) / 16777216.0f) && close(k[13], 1.0f / 60.0f), "frame 1's number, the step");
  expect(close(k[15], 0.6f) && k[16] == 1.5f && k[17] == 2.0f && k[18] == 512.0f && k[19] == 608.0f,
         "the glow by day less by the dark, the projection, the counts");
  float age[8], seed[8];
  ex::skin_strikes(clock, -1.0f, age, seed);
  float flash = 0.0f;
  for (int i = 0; i < 6; ++i) {
    expect(k[20 + i] == age[i] && k[28 + i] == seed[i], "the strikes' age and seed " + std::to_string(i));
    if (age[i] >= 0.0f) flash = std::max(flash, age[i] < 0.3f ? 1.0f : std::exp(-(age[i] - 0.3f) * 9.0f));
  }
  expect(k[26] == -1.0f && k[27] == age[7] && k[12] == flash, "no charge; the flash from the bolts alone");
  expect(close(k[34], -0.35f) && close(k[35], 1.02f), "no points: the smoke's stretch of the settings");
  bool zero = true;
  for (int i = 36; i < 56; ++i) zero = zero && (i == 47 ? close(k[i], 0.5f) : k[i] == 0.0f);
  expect(zero, "no points: the gun's vectors 0, gun_up.w the aim");
  expect(k[56] == 0.0f && close(k[57], 0.03f) && close(k[58], 0.13f) && k[59] == 0.0f,
         "mg: under the gun, 3 cm along, 13 cm long, no bolts");
  in.after_night = true;
  storm.set_magazine(1);
  s.bolts = 1.0f;
  ex::overlay_constants(k, in, storm, clock, 1e6, 0.02f, 2, s);
  expect(k[11] == -0.5f && close(k[15], 0.8f) && k[56] == 1.0f && k[59] == 1.0f && k[39] == 0.0f,
         "after the night pass: the dark negative, the glow 0.8; the Type 100; the bolts on (mg.w)");
  expect(close(k[14], float((2u * 2654435761u) & 0xFFFFFFu) / 16777216.0f), "frame 2's number (32 bit wrap)");

  // A gun frame (as in the skin's test: the body bone at (0, -1.2, 0.5), clip x = 2 x, clip y = 3 y, clip w = z).
  ex::SkinStorm gun;
  const ex::SkinGunModel& thompson = ex::kSkinGuns[0];
  const float bone[12] = {1, 0, 0, 0.0f, 0, 1, 0, -1.2f, 0, 0, 1, 0.5f};
  float mag[12];
  for (int i = 0; i < 12; ++i) mag[i] = bone[i];
  mag[3] += thompson.mag_rest[0], mag[7] += thompson.mag_rest[1], mag[11] += thompson.mag_rest[2];
  const float vp[16] = {2, 0, 0, 0, 0, 3, 0, 0, 0, 0, 1, -0.1f, 0, 0, 1, 0};
  gun.gun_frame(bone, mag, vp, 2.0f, 3.0f, nullptr, 10.0, 1e6);
  ex::OverlaySettings plain;
  expect(ex::overlay_constants(k, in, gun, 10.0, 1.05e6, 0.02f, 3, plain), "a gun frame drawn lately: points");
  expect(k[34] == -1.0f && k[35] == 1.0f, "with points the stretch is the barrel's line, end to end");
  expect(close(k[36], 0.0f, 1e-5f) && close(k[37], 0.026f, 1e-5f) && close(k[38], 0.646f, 1e-5f) && k[39] == 1.0f &&
             close(k[42], 1.366f, 1e-5f) && close(k[45], 1.0f, 1e-5f) && close(k[47], 0.5f) &&
             close(k[50], 0.945f, 1e-5f) && close(k[53], -0.175f, 1e-5f),
         "the back, the muzzle, the up (its w the aim), the magazine's top and end");
  expect(!ex::overlay_constants(k, in, gun, 10.0, 1.2e6, 0.02f, 3, plain) && k[39] == 0.0f,
         "not drawn lately: no points, nothing left");
  {
    float behind[12], m2[12];
    for (int i = 0; i < 12; ++i) behind[i] = bone[i], m2[i] = mag[i];
    behind[11] = -2.0f;
    m2[11] += -2.5f;
    ex::SkinStorm away;
    away.gun_frame(behind, m2, vp, 2.0f, 3.0f, nullptr, 10.0, 1e6);
    expect(!ex::overlay_constants(k, in, away, 10.0, 1e6, 0.02f, 3, plain), "the muzzle behind the eye: no points");
    expect(k[39] == 1.0f && close(k[34], -0.35f) && close(k[35], 1.02f),
           "but its points stay (gun_back.w 1), as GunPoints leaves them; the stretch of the settings");
  }
  // A new magazine: out, then in at 14 s; its charge's age and flash.
  for (float off : {0.05f, 0.005f}) {
    for (int i = 0; i < 12; ++i) mag[i] = bone[i];
    mag[3] += thompson.mag_rest[0] + off, mag[7] += thompson.mag_rest[1], mag[11] += thompson.mag_rest[2];
    gun.gun_frame(bone, mag, vp, 2.0f, 3.0f, nullptr, off > 0.01f ? 13.0 : 14.0, 4e6);
  }
  plain.held = 0.3f;  // every bolt held at 0.3 s
  ex::overlay_constants(k, in, gun, 14.5, 4e6, 0.02f, 4, plain);
  expect(k[26] == 0.5f && k[20] == 0.3f && k[25] == 0.3f && k[12] == 1.0f,
         "a charge of 0.5 s in the seventh age; bolts held at 0.3 s flash fully");
  plain.held = 30.0f;  // held long past: their flash spent, the charge's left
  ex::overlay_constants(k, in, gun, 14.5, 4e6, 0.02f, 4, plain);
  expect(close(k[12], std::exp(-1.5f)), "the flash of a charge 0.5 s old: exp(-1.5)");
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

void image_barrier(Gpu& g, VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspects, VkImageLayout from,
                   VkImageLayout to) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
  b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
  b.oldLayout = from;
  b.newLayout = to;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = image;
  b.subresourceRange = {aspects, 0, VK_REMAINING_MIP_LEVELS, 0, 1};
  g.device->fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0,
                                    nullptr, 0, nullptr, 1, &b);
}

struct TestImage {
  Image image;
  VkImageView view = VK_NULL_HANDLE;
  uint32_t width = 0, height = 0;
  VkImageAspectFlags aspects = VK_IMAGE_ASPECT_COLOR_BIT;
};

// An image filled from `texels` (rows top first), left in SHADER_READ_ONLY_OPTIMAL.
bool upload(Gpu& g, TestImage& t, uint32_t w, uint32_t h, VkFormat format, uint32_t texel, const void* texels) {
  const bool depth = format == VK_FORMAT_D32_SFLOAT;
  t.width = w, t.height = h;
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
  vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vi.format = format;
  vi.subresourceRange = {t.aspects, 0, 1, 0, 1};
  if (g.device->fn.vkCreateImageView(g.device->handle, &vi, nullptr, &t.view) != VK_SUCCESS) return false;
  Buffer staging;
  const size_t bytes = size_t(w) * h * texel;
  if (!g.allocator->make_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, MemoryUse::kUpload, staging)) return false;
  std::memcpy(staging.data(), texels, bytes);
  g.allocator->flush(staging.memory);
  VkCommandBuffer cmd = g.pool->begin();
  image_barrier(g, cmd, t.image.handle, t.aspects, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  VkBufferImageCopy c{};
  c.imageSubresource = {t.aspects, 0, 0, 1};
  c.imageExtent = {w, h, 1};
  g.device->fn.vkCmdCopyBufferToImage(cmd, staging.handle, t.image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
  image_barrier(g, cmd, t.image.handle, t.aspects, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  const bool ok = run(g, cmd);
  g.allocator->destroy(staging);
  return ok;
}

bool upload_half(Gpu& g, TestImage& t, uint32_t w, uint32_t h, const std::vector<float>& rgba) {
  std::vector<uint16_t> halves(rgba.size());
  for (size_t i = 0; i < rgba.size(); ++i) halves[i] = float_to_half(rgba[i]);
  return upload(g, t, w, h, VK_FORMAT_R16G16B16A16_SFLOAT, 8, halves.data());
}

void free_image(Gpu& g, TestImage& t) {
  if (t.view) g.device->fn.vkDestroyImageView(g.device->handle, t.view, nullptr);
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
  image_barrier(g, cmd, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
  VkBufferImageCopy c{};
  c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
  c.imageExtent = {w, h, 1};
  g.device->fn.vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back.handle, 1, &c);
  image_barrier(g, cmd, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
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

struct Particle {
  float pa[4], vl[4], ts[4];
};

std::vector<Particle> read_particles(Gpu& g, VkBuffer buffer) {
  Buffer back;
  const size_t bytes = size_t(ex::kOverlayParticles) * sizeof(Particle);
  std::vector<Particle> out;
  if (!buffer || !g.allocator->make_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::kReadback, back))
    return out;
  VkCommandBuffer cmd = g.pool->begin();
  VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
  mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  g.device->fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb,
                                    0, nullptr, 0, nullptr);
  const VkBufferCopy region{0, 0, bytes};
  g.device->fn.vkCmdCopyBuffer(cmd, buffer, back.handle, 1, &region);
  if (run(g, cmd)) {
    g.allocator->invalidate(back.memory);
    out.resize(ex::kOverlayParticles);
    std::memcpy(out.data(), back.data(), bytes);
  }
  g.allocator->destroy(back);
  return out;
}

// The picture: a colour target, its depth, the mesh pass's target.
constexpr uint32_t kW = 256, kH = 144;
constexpr float kGunDepth = 0.1f / 0.35f, kFarDepth = 0.01f, kNearDepth = 1.0f;  // 35 cm, 10 m, 10 cm
constexpr int kOccX0 = 100, kOccX1 = 130, kOccY0 = 40, kOccY1 = 110;           // the near patch (10 cm)

bool on_gun(uint32_t x, uint32_t y) {
  const float dx = (float(x) + 0.5f - 150.0f) / 60.0f, dy = (float(y) + 0.5f - 85.0f) / 22.0f;
  return dx * dx + dy * dy <= 1.0f;
}
bool occluded(uint32_t x, uint32_t y) {
  return int(x) >= kOccX0 && int(x) < kOccX1 && int(y) >= kOccY0 && int(y) < kOccY1;
}

std::vector<float> over_texels(bool gun) {
  std::vector<float> t(size_t(kW) * kH * 4, 0.0f);
  for (uint32_t y = 0; y < kH; ++y) {
    for (uint32_t x = 0; x < kW; ++x) {
      if (!gun || !on_gun(x, y)) continue;
      const float s = 0.5f + 0.5f * std::sin(float(x) * 0.21f + float(y) * 0.13f);
      float* p = &t[(size_t(y) * kW + x) * 4];
      p[0] = 0.15f * s, p[1] = 0.35f * s, p[2] = 0.9f * s, p[3] = 1.0f;
    }
  }
  return t;
}

std::vector<float> depth_texels() {
  std::vector<float> d(size_t(kW) * kH, kFarDepth);
  for (uint32_t y = 0; y < kH; ++y) {
    for (uint32_t x = 0; x < kW; ++x) {
      if (occluded(x, y)) d[size_t(y) * kW + x] = kNearDepth;
      else if (on_gun(x, y)) d[size_t(y) * kW + x] = kGunDepth;
    }
  }
  return d;
}

std::vector<float> picture_texels() {
  std::vector<float> c(size_t(kW) * kH * 4);
  for (size_t i = 0; i < c.size(); i += 4) c[i] = 0.20f, c[i + 1] = 0.25f, c[i + 2] = 0.30f, c[i + 3] = 0.75f;
  return c;
}

// The constants of the GPU cases: a gun in the weapon's view space whose points project onto the patch above (its
// middle at about pixel (150, 85)), a new magazine's charge 0.2 s old, no bolt of the storm and no strike.
void base_constants(float (&k)[ex::kOverlayConstants]) {
  for (float& v : k) v = 0.0f;
  k[0] = kW, k[1] = kH, k[2] = kW, k[3] = kH, k[4] = (kW + 3) / 4, k[5] = (kH + 3) / 4, k[6] = 0.5f, k[7] = 0.0f;
  k[8] = 12.5f, k[9] = 1.0f, k[10] = 0.3f, k[11] = 0.0f;
  k[12] = 0.8f, k[13] = 1.0f / 60.0f, k[14] = 0.25f, k[15] = 1.0f;
  k[16] = 1.2f, k[17] = 1.2f * float(kW) / float(kH), k[18] = 512.0f, k[19] = 608.0f;
  for (int i = 20; i < 28; ++i) k[i] = -1.0f;
  k[26] = 0.2f;  // the charge
  for (int i = 28; i < 34; ++i) k[i] = float(i) * 1.37f;
  k[34] = -1.0f, k[35] = 1.0f;
  // The gun's points: the middle of its line at the patch's middle, 35 cm away, the barrel going away to the right.
  const float z = 0.35f, cx = (150.0f / kW * 2.0f - 1.0f) * z / k[16], cy = (1.0f - 85.0f / kH * 2.0f) * z / k[17];
  const float back[3] = {cx - 0.10f, cy - 0.01f, z - 0.12f}, muzzle[3] = {cx + 0.10f, cy + 0.01f, z + 0.12f};
  for (int c = 0; c < 3; ++c) k[36 + c] = back[c], k[40 + c] = muzzle[c];
  k[39] = 1.0f;
  k[44] = 0.0f, k[45] = 1.0f, k[46] = 0.0f, k[47] = 0.0f;
  k[48] = cx + 0.01f, k[49] = cy - 0.03f, k[50] = z, k[52] = cx + 0.01f, k[53] = cy - 0.15f, k[54] = z - 0.02f;
  k[56] = 0.0f, k[57] = 0.03f, k[58] = 0.13f, k[59] = 0.0f;
}

// A texel of an RGBA image (floats) and a bilinear read as the sampler has it (clamped to the edge).
const float* texel(const std::vector<float>& img, uint32_t w, int x, int y) { return &img[(size_t(y) * w + x) * 4]; }
void bilinear(const std::vector<float>& img, uint32_t w, uint32_t h, float u, float v, float (&out)[4]) {
  const float tx = u * float(w) - 0.5f, ty = v * float(h) - 0.5f;
  const int x0 = int(std::floor(tx)), y0 = int(std::floor(ty));
  const float fx = tx - float(x0), fy = ty - float(y0);
  auto at = [&](int x, int y) {
    return texel(img, w, std::clamp(x, 0, int(w) - 1), std::clamp(y, 0, int(h) - 1));
  };
  for (int c = 0; c < 4; ++c)
    out[c] = mixf(mixf(at(x0, y0)[c], at(x0 + 1, y0)[c], fx), mixf(at(x0, y0 + 1)[c], at(x0 + 1, y0 + 1)[c], fx), fy);
}

// The frame's passes recorded and run; the picture moved to the colour attachment's layout and back.
bool draw_once(Gpu& g, ex::SkinOverlay& o, TestImage& color, TestImage& depth, TestImage& over,
               const float (&k)[ex::kOverlayConstants], bool fx) {
  VkCommandBuffer cmd = g.pool->begin();
  image_barrier(g, cmd, color.image.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
  const bool drew = o.draw_with(cmd, color.view, VK_FORMAT_R16G16B16A16_SFLOAT, depth.view, over.view, k, fx);
  image_barrier(g, cmd, color.image.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  const bool ran = run(g, cmd);
  o.end_frame();
  return drew && ran;
}

struct Scene {
  TestImage color, depth, over, dark;
  bool make(Gpu& g) {
    const std::vector<float> d = depth_texels();
    return upload_half(g, color, kW, kH, picture_texels()) && upload(g, depth, kW, kH, VK_FORMAT_D32_SFLOAT, 4, d.data()) &&
           upload_half(g, over, kW, kH, over_texels(true)) && upload_half(g, dark, kW, kH, over_texels(false));
  }
  void free(Gpu& g) {
    free_image(g, color), free_image(g, depth), free_image(g, over), free_image(g, dark);
  }
};

// ---- The quarter, the anchor and the apply ----

void test_light(Gpu& g) {
  Scene s;
  expect(s.make(g), "the scene uploaded");
  ex::SkinOverlay o;
  std::string error;
  expect(o.create(*g.device, *g.allocator, &error), "the overlay made " + error);
  float k[ex::kOverlayConstants];
  base_constants(k);
  {
    float small[ex::kOverlayConstants];
    std::memcpy(small, k, sizeof(k));
    small[1] = 63.0f;
    VkCommandBuffer cmd = g.pool->begin();
    expect(!o.draw_with(cmd, s.color.view, VK_FORMAT_R16G16B16A16_SFLOAT, s.depth.view, s.over.view, small, false),
           "a view under 64 high: nothing");
    expect(!o.draw_with(cmd, s.color.view, VK_FORMAT_R16G16B16A16_SFLOAT, s.depth.view, VK_NULL_HANDLE, k, false),
           "no mesh pass target: nothing");
    expect(run(g, cmd), "an empty command buffer ran");
  }
  expect(draw_once(g, o, s.color, s.depth, s.over, k, false), "the overlay drawn");
  const uint32_t qw = o.quarter_width(), qh = o.quarter_height();
  expect(qw == 64 && qh == 36, "the quarter a quarter the view (rounded up)");

  // The extract.
  const std::vector<float> over = over_texels(true);
  std::vector<float> over_h(over.size());
  for (size_t i = 0; i < over.size(); ++i) over_h[i] = as_half(over[i]);
  std::vector<float> q[4];
  for (uint32_t m = 0; m < 4; ++m) q[m] = read_half(g, o.quarter_image(), qw, qh, m);
  {
    double worst = 0.0;
    bool ok = !q[0].empty();
    for (uint32_t y = 0; ok && y < qh; ++y) {
      for (uint32_t x = 0; x < qw; ++x) {
        float want[4] = {};
        for (int j = 0; j < 2; ++j) {
          for (int i = 0; i < 2; ++i) {
            const float px = float(x) * 4.0f + float(i) * 2.0f + 1.0f, py = float(y) * 4.0f + float(j) * 2.0f + 1.0f;
            const int tx = int(std::min(px * k[2] / k[0], k[2] - 1.0f)), ty = int(std::min(py * k[3] / k[1], k[3] - 1.0f));
            for (int c = 0; c < 4; ++c) want[c] += texel(over_h, kW, tx, ty)[c];
          }
        }
        for (int c = 0; c < 4; ++c) {
          const double d = std::fabs(double(texel(q[0], qw, int(x), int(y))[c]) - want[c] * 0.25);
          worst = std::max(worst, d);
          ok = ok && d <= 1e-3 + std::fabs(want[c]) / 512.0;
        }
      }
    }
    std::printf("overlay extract: largest difference from kBloomExtractPS %.6f\n", worst);
    expect(ok, "the quarter as kBloomExtractPS has it (the light, the gun's alpha)");
  }

  // The anchor: kAnchorPS over level 3, eased from its clear (0.5, 0.5, 0, 0) by its alpha.
  const std::vector<float> anchor = read_half(g, o.anchor_image(), 8, 1, 0);
  const std::vector<float> depth = depth_texels();
  float want[8][4];
  {
    const float aspect = k[0] / k[1];
    const float used[2] = {k[0] * 0.25f / k[4], k[1] * 0.25f / k[5]};
    const float proj[2] = {std::max(k[16], 0.1f), std::max(k[17], 0.1f)};
    double W = 0, Wz = 0, M[2] = {}, S[3] = {}, M3[3] = {}, D3[3] = {}, O3[3] = {}, big = 0;
    for (int y = 0; y < 10; ++y) {
      for (int x = 0; x < 24; ++x) {
        const float u = (float(x) + 0.5f) / 24.0f, v = (float(y) + 0.5f) / 10.0f;
        float t[4];
        bilinear(q[3], qw >> 3, qh >> 3, u * used[0], v * used[1], t);
        const float p[2] = {u * aspect, v};
        W += t[3], M[0] += t[3] * p[0], M[1] += t[3] * p[1];
        S[0] += t[3] * p[0] * p[0], S[1] += t[3] * p[1] * p[1], S[2] += t[3] * p[0] * p[1];
        const int dx = int(std::min(u * k[2], k[2] - 1.0f)), dy = int(std::min(v * k[3], k[3] - 1.0f));
        const float dz = depth[size_t(dy) * kW + dx];
        if (dz > 0.0667f) {
          const float z = 0.1f / dz;
          const float qv[3] = {(u * 2.0f - 1.0f) * z / proj[0], (1.0f - v * 2.0f) * z / proj[1], z};
          Wz += t[3];
          for (int c = 0; c < 3; ++c) M3[c] += t[3] * qv[c], D3[c] += t[3] * qv[c] * qv[c];
          O3[0] += t[3] * qv[0] * qv[1], O3[1] += t[3] * qv[0] * qv[2], O3[2] += t[3] * qv[1] * qv[2];
        }
      }
    }
    const double sum = std::max(W, 1e-6), sum3 = std::max(Wz, 1e-6);
    const double mid[2] = {M[0] / sum, M[1] / sum}, mid3[3] = {M3[0] / sum3, M3[1] / sum3, M3[2] / sum3};
    const double cover = W / 240.0;
    const float seen = (cover >= 2e-3 ? 1.0f : 0.0f) * k[10], seen3 = (cover >= 2e-3 && Wz >= 1e-6) ? 1.0f : 0.0f;
    const float out[8][4] = {
        {float(mid[0]), float(mid[1]), 0.0f, seen},
        {float(S[0] / sum - mid[0] * mid[0]), float(S[1] / sum - mid[1] * mid[1]), float(S[2] / sum - mid[0] * mid[1]),
         seen},
        {0.0f, 0.0f, 0.0f, 0.0f},
        {float(cover), 0.0f, 0.0f, k[10]},
        {float(mid3[0]), float(mid3[1]), float(mid3[2]), seen3},
        {float(D3[0] / sum3 - mid3[0] * mid3[0]), float(D3[1] / sum3 - mid3[1] * mid3[1]),
         float(D3[2] / sum3 - mid3[2] * mid3[2]), seen3},
        {float(O3[0] / sum3 - mid3[0] * mid3[1]), float(O3[1] / sum3 - mid3[0] * mid3[2]),
         float(O3[2] / sum3 - mid3[1] * mid3[2]), seen3},
        {float(O3[0] / sum3 - mid3[0] * mid3[1]), float(O3[1] / sum3 - mid3[0] * mid3[2]),
         float(O3[2] / sum3 - mid3[1] * mid3[2]), seen3},
    };
    const float cleared[4] = {0.5f, 0.5f, 0.0f, 0.0f};
    for (int i = 0; i < 8; ++i) {
      for (int c = 0; c < 3; ++c) want[i][c] = out[i][c] * out[i][3] + cleared[c] * (1.0f - out[i][3]);
      want[i][3] = 0.0f;  // never written
    }
    big = std::max({S[0] / sum, S[1] / sum, D3[2] / sum3});
    std::printf("overlay anchor: cover %.4f, the gun's middle on the screen %.3f %.3f, in its view space %.3f %.3f %.3f\n",
                cover, mid[0], mid[1], mid3[0], mid3[1], mid3[2]);
    bool ok = anchor.size() == 32;
    double worst = 0.0;
    for (int i = 0; ok && i < 8; ++i) {
      for (int c = 0; c < 4; ++c) {
        const double got = anchor[size_t(i) * 4 + size_t(c)], d = std::fabs(got - want[i][c]);
        // (The second moments less the square of the mean: their differences are a small part of what they are made
        // from, so the bilinear weights' rounding is allowed in proportion to the moments.)
        const bool moment = i == 1 || i >= 5;
        const double allowed = moment ? 0.004 + 0.02 * big : 0.004 + 0.01 * std::fabs(want[i][c]);
        worst = std::max(worst, d);
        if (d > allowed) {
          ok = false;
          std::printf("anchor texel %d channel %d: %.5f, the model %.5f\n", i, c, got, want[i][c]);
        }
      }
    }
    expect(ok, "the anchor as kAnchorPS has it, eased by its alpha, its alpha never written");
    expect(cover > 0.02 && seen3 == 1.0f, "the case: the gun seen, with its depth");
  }

  // The apply: over kAreaVS's triangle only, the light (d.w 1), the bloom (b.z 0.5) and the charge's light on the gun.
  {
    const std::vector<float> pic = read_half(g, s.color.image.handle, kW, kH, 0);
    const std::vector<float> base = picture_texels();
    const float C[2] = {anchor[0], anchor[1]}, cov[3] = {anchor[4], anchor[5], anchor[6]}, cover = anchor[12];
    const float tr = 0.5f * (cov[0] + cov[1]), df = 0.5f * (cov[0] - cov[1]);
    const float sd = std::clamp(std::sqrt(std::max(tr + std::sqrt(df * df + cov[2] * cov[2]), 1e-6f)), 0.05f, 0.20f);
    const float reach = 2.7f * sd + 0.08f;
    const float ox = C[0] - reach, oy = C[1] - reach, side = 4.0f * reach, margin = 1.5f / float(kH);
    uint32_t inside = 0, outside = 0, lit = 0;
    bool in_ok = true, out_ok = !pic.empty() && cover > 1e-3f;
    double worst = 0.0;
    for (uint32_t y = 0; out_ok && y < kH; ++y) {
      for (uint32_t x = 0; x < kW; ++x) {
        const float lx = (float(x) + 0.5f) / float(kH) - ox, ly = (float(y) + 0.5f) / float(kH) - oy;
        const float edge = std::min({lx, ly, (side - lx - ly) / std::sqrt(2.0f)});
        const float* got = texel(pic, kW, int(x), int(y));
        const float* was = texel(base, kW, int(x), int(y));
        if (edge < -margin) {
          ++outside;
          for (int c = 0; c < 4; ++c) out_ok = out_ok && got[c] == as_half(was[c]);
          continue;
        }
        if (edge < margin) continue;
        ++inside;
        // kBloomApplyPSMain.
        const float fcx = float(x) + 0.5f, fcy = float(y) + 0.5f;
        float fx[4], b1[4], b2[4], b3[4];
        bilinear(over_h, kW, kH, fcx * k[2] / k[0] / kW, fcy * k[3] / k[1] / kH, fx);
        const float u = fcx * 0.25f / k[4], v = fcy * 0.25f / k[5];
        bilinear(q[1], qw >> 1, qh >> 1, u, v, b1), bilinear(q[2], qw >> 2, qh >> 2, u, v, b2);
        bilinear(q[3], qw >> 3, qh >> 3, u, v, b3);
        float add[3];
        for (int c = 0; c < 3; ++c) add[c] = fx[c] * k[15] + (b1[c] * 0.45f + b2[c] * 0.35f + b3[c] * 0.20f) * k[6];
        const float dz = depth[size_t(y) * kW + x];
        if (fx[3] > 0.5f && dz > 0.0667f && k[16] > 0.01f && k[9] > 0.0f && k[12] > 0.0f) {
          const float z = 0.1f / dz, vx = fcx / k[0], vy = fcy / k[1];
          const V3 p = v3((vx * 2.0f - 1.0f) * z / k[16], (1.0f - vy * 2.0f) * z / k[17], z);
          // LightningAt with no bolt and no strike: the charge from the magazine's well.
          const V3 to = v3(k[48], k[49], k[50]) - p;
          const float light = 2.5f * std::exp(-k[26] * 4.0f) / (1.0f + dot(to, to) / (0.07f * 0.07f));
          const float tint[3] = {0.30f, 0.55f, 1.0f};
          for (int c = 0; c < 3; ++c) add[c] += tint[c] * light * 0.13f * k[9];
          ++lit;
        }
        for (int c = 0; c < 3; ++c) {
          const float w = as_half(was[c]) + add[c];
          const double d = std::fabs(double(got[c]) - w);
          worst = std::max(worst, d);
          in_ok = in_ok && d <= 0.004 + 0.01 * std::fabs(add[c]) + std::fabs(w) / 512.0;
        }
        in_ok = in_ok && got[3] == as_half(was[3]);
      }
    }
    std::printf("overlay apply: %u pixels inside its triangle (%u lit by the charge), %u outside; largest difference "
                "%.5f\n", inside, lit, outside, worst);
    expect(out_ok && outside > 1000, "outside kAreaVS's triangle the picture untouched");
    expect(in_ok && inside > 1000 && lit > 500, "inside: the light, its bloom and the charge's light as kBloomApplyPS");
  }
  o.destroy();
  s.free(g);
}

// ---- The particles: their steps against the model ----

uint32_t mixed(uint32_t x) {
  x ^= x >> 16, x *= 0x7FEB352Du, x ^= x >> 15, x *= 0x846CA68Bu, x ^= x >> 16;
  return x;
}
float rnd(uint32_t& s) {
  s = mixed(s + 0x9E3779B9u);
  return float(s & 0xFFFFFFu) / 16777216.0f;
}

// kFxCSMain for the smoke, with no charge, no strike and the bolts off (so no spark is born); `cover` the anchor's.
void fx_step(std::vector<Particle>& ps, const float (&k)[ex::kOverlayConstants], float cover) {
  const Gun g = gun_frame(k);
  const float dt = k[13], t = k[8], zf = k[34], zt = k[35];
  const bool seen = cover > 2e-3f && k[9] > 0.05f;
  for (uint32_t i = 0; i < ex::kOverlayParticles && float(i) < k[19]; ++i) {
    uint32_t s = mixed(i * 747796405u + uint32_t(k[14] * 16777216.0f));
    Particle p = ps[i];
    const bool smoke = float(i) < k[18];
    if (p.vl[3] > 0.0f) {
      p.pa[3] += dt;
      if (p.pa[3] >= p.vl[3]) {
        p.vl[3] = 0.0f;
      } else if (smoke) {
        const float r = std::max(p.pa[2], 0.012f);
        const float part = std::clamp((p.pa[0] / g.half_len - zf) / std::max(zt - zf, 0.05f), 0.0f, 1.2f);
        const float on = std::clamp(p.pa[0] / g.half_len * 0.5f + 0.5f, 0.0f, 1.0f);
        const float settle = gun_reach(k, on, p.pa[1]) + 0.004f + (p.vl[0] - 0.85f) * 0.022f;
        p.pa[1] -= 1.2f * 6.2832f * 2.0f * (0.087f + 0.053f * part) / std::max(zt - zf, 0.05f) * dt;
        p.pa[2] += ((settle - r) * 2.5f + 0.004f * std::sin(p.pa[1] * 3.0f + p.pa[0] * 40.0f + t * 0.6f + p.ts[1])) * dt;
        p.pa[0] += 2.0f * g.half_len * (0.087f + 0.053f * part) * dt;
        if (part > 1.15f) p.vl[3] = 0.0f;
      }
    }
    if (p.vl[3] <= 0.0f && seen && smoke && rnd(s) < dt * 2.5f) {
      const float arm = std::floor(rnd(s) * 2.0f);
      const float wide = 0.85f + 0.35f * rnd(s);
      const float turn = arm * 3.1416f + 0.3f * t + (rnd(s) - 0.5f) * 0.6f;
      const float from = zf + 0.14f * rnd(s) * (zt - zf);
      const float pa[4] = {from * g.half_len, turn,
                           gun_reach(k, std::clamp(from * 0.5f + 0.5f, 0.0f, 1.0f), turn) + 0.006f +
                               (wide - 0.85f) * 0.022f,
                           0.0f};
      std::memcpy(p.pa, pa, sizeof(pa));
      p.vl[0] = wide, p.vl[1] = p.vl[2] = 0.0f, p.vl[3] = 9.0f;
      const float id = rnd(s) * 100.0f;
      const float size = 0.0060f + 0.0040f * rnd(s);
      p.ts[0] = 0.0f, p.ts[1] = id, p.ts[2] = size, p.ts[3] = 0.0f;
    }
    ps[i] = p;
  }
}

void test_particles(Gpu& g) {
  Scene s;
  expect(s.make(g), "the scene uploaded");
  ex::SkinOverlay o;
  std::string error;
  expect(o.create(*g.device, *g.allocator, &error), "the overlay made " + error);
  float k[ex::kOverlayConstants];
  base_constants(k);
  k[26] = -1.0f;  // no charge: no spark is born
  std::vector<Particle> model(ex::kOverlayParticles);
  std::memset(model.data(), 0, model.size() * sizeof(Particle));
  bool ok = true;
  double worst = 0.0;
  uint32_t alive = 0;
  for (int step = 0; step < 4; ++step) {
    k[8] = 12.5f + float(step) / 60.0f;
    k[14] = float((uint32_t(step + 1) * 2654435761u) & 0xFFFFFFu) / 16777216.0f;
    expect(draw_once(g, o, s.color, s.depth, s.over, k, true), "a step drawn with its particles");
    const std::vector<float> anchor = read_half(g, o.anchor_image(), 8, 1, 0);
    fx_step(model, k, anchor.empty() ? 0.0f : anchor[12]);
    const std::vector<Particle> got = read_particles(g, o.particles_buffer());
    if (got.size() != model.size()) {
      ok = false;
      break;
    }
    alive = 0;
    for (size_t i = 0; i < got.size(); ++i) {
      const bool a = got[i].vl[3] > 0.0f, b = model[i].vl[3] > 0.0f;
      alive += a ? 1 : 0;
      if (a != b) {
        ok = false;
        std::printf("step %d particle %zu: alive %d, the model %d\n", step, i, int(a), int(b));
        continue;
      }
      const float* gv = got[i].pa;
      const float* mv = model[i].pa;
      for (int c = 0; c < 12; ++c) {
        const double d = std::fabs(double(gv[c]) - mv[c]);
        worst = std::max(worst, d);
        if (d > 2e-4 + std::fabs(mv[c]) * 2e-5) {
          ok = false;
          std::printf("step %d particle %zu value %d: %.6f, the model %.6f\n", step, i, c, gv[c], mv[c]);
        }
      }
    }
    // Keep the model on the GPU's values, so that each step is checked by itself.
    model = got;
  }
  std::printf("overlay particles: %u alive after 4 steps, largest difference from kFxCS %.7f\n", alive, worst);
  expect(ok && alive > 20, "four steps of the smoke as kFxCS has them (born at the back, carried round the gun)");
  bool sparks = true;
  for (uint32_t i = ex::kOverlaySmoke; i < ex::kOverlayParticles; ++i) sparks = sparks && model[i].vl[3] == 0.0f;
  expect(sparks, "no spark born without a charge or the bolts");

  // The particles drawn: 90 more steps, then a frame over a plain picture with no light and no gun in the mesh pass
  // (so the apply adds nothing): only the particles change the picture.
  for (int step = 4; step < 94; ++step) {
    k[8] = 12.5f + float(step) / 60.0f;
    k[14] = float((uint32_t(step + 1) * 2654435761u) & 0xFFFFFFu) / 16777216.0f;
    draw_once(g, o, s.color, s.depth, s.over, k, true);
  }
  TestImage plain;
  expect(upload_half(g, plain, kW, kH, picture_texels()), "a plain picture");
  expect(draw_once(g, o, plain, s.depth, s.dark, k, true), "the particles drawn");
  const std::vector<float> pic = read_half(g, plain.image.handle, kW, kH, 0);
  const std::vector<float> base = picture_texels();
  // Where they can be: round the gun's line (to 1.4 half lengths from its middle), 10 cm off it at most, projected.
  const Gun gun = gun_frame(k);
  float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
  for (int i = 0; i <= 40; ++i) {
    const V3 c = gun.mid + gun.axis * (gun.half_len * (float(i) / 20.0f - 1.0f) * 1.4f);
    for (int corner = 0; corner < 8; ++corner) {
      const V3 p = c + v3(corner & 1 ? 0.10f : -0.10f, corner & 2 ? 0.10f : -0.10f, corner & 4 ? 0.10f : -0.10f);
      const float z = std::max(p.z, 0.06f);
      const float nx = k[16] * p.x / z, ny = k[17] * p.y / z;
      const float sx = (nx + 1.0f) * 0.5f * kW, sy = (1.0f - ny) * 0.5f * kH;
      lo[0] = std::min(lo[0], sx), lo[1] = std::min(lo[1], sy), hi[0] = std::max(hi[0], sx), hi[1] = std::max(hi[1], sy);
    }
  }
  uint32_t changed = 0, stray = 0, through = 0;
  bool alpha = !pic.empty();
  for (uint32_t y = 0; alpha && y < kH; ++y) {
    for (uint32_t x = 0; x < kW; ++x) {
      const float* got = texel(pic, kW, int(x), int(y));
      const float* was = texel(base, kW, int(x), int(y));
      alpha = alpha && got[3] == as_half(was[3]);
      bool diff = false;
      for (int c = 0; c < 3; ++c) diff = diff || got[c] != as_half(was[c]);
      if (!diff) continue;
      ++changed;
      if (float(x) < lo[0] || float(x) > hi[0] || float(y) < lo[1] || float(y) > hi[1]) ++stray;
      if (occluded(x, y)) ++through;
    }
  }
  std::printf("overlay particles drawn: %u pixels changed, %u outside the gun's box, %u where the picture is nearer\n",
              changed, stray, through);
  expect(changed > 200 && stray == 0, "the smoke drawn round the gun only");
  expect(through == 0, "never where the picture is nearer than the smoke (the patch 10 cm away)");
  expect(alpha, "the picture's alpha kept");
  free_image(g, plain);
  o.destroy();
  s.free(g);
}

// ---- The bolts ----

std::vector<float> fresh_frame(Gpu& g, Scene& s, const float (&k)[ex::kOverlayConstants], bool fx) {
  // A new overlay's first frame (its particles just born, so drawn with nothing yet) over a plain picture.
  ex::SkinOverlay o;
  std::string error;
  TestImage pic;
  std::vector<float> out;
  if (o.create(*g.device, *g.allocator, &error) && upload_half(g, pic, kW, kH, picture_texels()) &&
      draw_once(g, o, pic, s.depth, s.over, k, fx))
    out = read_half(g, pic.image.handle, kW, kH, 0);
  o.destroy();
  free_image(g, pic);
  return out;
}

void test_bolts(Gpu& g) {
  Scene s;
  expect(s.make(g), "the scene uploaded");
  float k[ex::kOverlayConstants];
  base_constants(k);
  k[26] = -1.0f;
  k[25] = 0.02f;  // the strike 0.02 s old: StrikeOn 1 when the bolts are on
  const std::vector<float> none = fresh_frame(g, s, k, false);
  const std::vector<float> off = fresh_frame(g, s, k, true);
  k[59] = 1.0f;
  const std::vector<float> on = fresh_frame(g, s, k, true);
  expect(!none.empty() && none.size() == off.size() && off.size() == on.size(), "three first frames read back");
  if (none.empty() || off.size() != none.size() || on.size() != none.size()) return;
  // The strike's path (StrikePoints without its small turn along the axis), projected.
  const Gun gun = gun_frame(k);
  const V3 base = gun.mid + gun.axis * k[57];
  const V3 eye = normalize(base) * -1.0f;
  const V3 p0 = base + gun.up * 0.06f, p1 = base + gun.up * 0.03f + eye * 0.012f, p2 = base + gun.mag * k[58] + eye * 0.02f;
  auto screen = [&](V3 p, float& sx, float& sy) {
    sx = (k[16] * p.x / p.z + 1.0f) * 0.5f * kW, sy = (1.0f - k[17] * p.y / p.z) * 0.5f * kH;
  };
  float a[2], b[2], c[2];
  screen(p0, a[0], a[1]), screen(p1, b[0], b[1]), screen(p2, c[0], c[1]);
  auto seg = [](float px, float py, const float* s0, const float* s1) {
    const float vx = s1[0] - s0[0], vy = s1[1] - s0[1];
    const float t = std::clamp(((px - s0[0]) * vx + (py - s0[1]) * vy) / std::max(vx * vx + vy * vy, 1e-6f), 0.0f, 1.0f);
    const float dx = px - s0[0] - vx * t, dy = py - s0[1] - vy * t;
    return std::sqrt(dx * dx + dy * dy);
  };
  // (The strike's jags reach about 3 cm off its line, its top 1 cm along the gun, its glow 3 pixels and its sparks 1 cm:
  // 4 cm at 30 cm is about 20 pixels here, and 5 more.)
  const float reach = 0.04f * k[16] * 0.5f * kW / 0.30f + 5.0f;
  uint32_t drawn = 0, distant = 0;
  bool darker = false, bolts_off = true;
  for (uint32_t y = 0; y < kH; ++y) {
    for (uint32_t x = 0; x < kW; ++x) {
      if (on_gun(x, y)) continue;  // (there the apply's light differs too: the strike lights the gun)
      const size_t i = (size_t(y) * kW + x) * 4;
      bool d_off = false, d_on = false;
      for (int ch = 0; ch < 3; ++ch) {
        d_off = d_off || off[i + size_t(ch)] != none[i + size_t(ch)];
        d_on = d_on || on[i + size_t(ch)] != off[i + size_t(ch)];
        darker = darker || on[i + size_t(ch)] < off[i + size_t(ch)];
      }
      bolts_off = bolts_off && !d_off;
      if (!d_on) continue;
      ++drawn;
      const float px = float(x) + 0.5f, py = float(y) + 0.5f;
      if (std::min(seg(px, py, a, b), seg(px, py, b, c)) > reach) ++distant;
    }
  }
  std::printf("overlay bolts: %u pixels lit off the gun with NXR_SKIN_BOLTS and a strike, %u of them far from its path\n",
              drawn, distant);
  expect(bolts_off, "the bolts off (mg.w 0): nothing drawn off the gun beyond what no particles give");
  expect(drawn > 30 && distant == 0 && !darker,
         "with them on and a strike: light added along the strike's path only (the bolt and its sparks)");
  s.free(g);
}

// ---- draw() ----

void test_draw(Gpu& g) {
  Scene s;
  expect(s.make(g), "the scene uploaded");
  ex::SkinOverlay o;
  std::string error;
  expect(o.create(*g.device, *g.allocator, &error), "the overlay made " + error);
  ex::SkinStorm storm;
  float base[ex::kOverlayConstants];
  base_constants(base);
  // A gun frame drawn lately (the body bone at the view's origin): its points need not be on the screen here.
  const ex::SkinGunModel& thompson = ex::kSkinGuns[0];
  const float bone[12] = {1, 0, 0, 0.0f, 0, 1, 0, 0.0f, 0, 0, 1, 0.0f};
  float mag[12];
  for (int i = 0; i < 12; ++i) mag[i] = bone[i];
  mag[3] += thompson.mag_rest[0], mag[7] += thompson.mag_rest[1], mag[11] += thompson.mag_rest[2];
  const float vp[16] = {1.2f, 0, 0, 0, 0, base[17], 0, 0, 0, 0, 1, -0.1f, 0, 0, 1, 0};
  ex::OverlayInputs in;
  in.width = kW, in.height = kH, in.depth_width = kW, in.depth_height = kH, in.px = 1.2f, in.py = base[17];
  ex::OverlaySettings settings;
  o.set_settings(settings);
  auto frame = [&](double clock, double micros) {
    VkCommandBuffer cmd = g.pool->begin();
    image_barrier(g, cmd, s.color.image.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    const bool drew = o.draw(cmd, s.color.view, VK_FORMAT_R16G16B16A16_SFLOAT, s.depth.view, s.over.view, in, storm,
                             clock, micros);
    image_barrier(g, cmd, s.color.image.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    const bool ran = run(g, cmd);
    o.end_frame();
    return drew && ran;
  };
  storm.gun_frame(bone, mag, vp, in.px, in.py, nullptr, 50.0, 2e6);
  float want[ex::kOverlayConstants];
  expect(frame(50.0, 2e6), "draw(): drawn");
  ex::overlay_constants(want, in, storm, 50.0, 2e6, 1.0f / 60.0f, 1, settings);
  expect(std::memcmp(want, o.constants(), sizeof(want)) == 0, "its constants as overlay_constants gives them, frame 1");
  expect(o.stats().draws == 1 && o.stats().fx_draws == 1, "the gun drawn lately: the particles ran");
  expect(frame(50.02, 2.02e6), "draw(): a second frame");
  ex::overlay_constants(want, in, storm, 50.02, 2.02e6, float(std::clamp(50.02 - 50.0, 0.001, 0.05)), 2, settings);
  expect(std::memcmp(want, o.constants(), sizeof(want)) == 0, "frame 2: its step 0.02 s and its number");
  expect(frame(50.04, 2.2e6) && o.stats().draws == 3 && o.stats().fx_draws == 2,
         "the gun not drawn for 0.2 s: no particles, the light still laid");
  settings.fx = 0.0f;
  o.set_settings(settings);
  storm.gun_frame(bone, mag, vp, in.px, in.py, nullptr, 50.06, 2.21e6);
  expect(frame(50.06, 2.21e6) && o.stats().fx_draws == 2, "NXR_SKIN_FX 0: no particles");
  in.width = 63;
  VkCommandBuffer cmd = g.pool->begin();
  expect(!o.draw(cmd, s.color.view, VK_FORMAT_R16G16B16A16_SFLOAT, s.depth.view, s.over.view, in, storm, 50.08, 2.22e6),
         "a view 63 wide: nothing");
  expect(run(g, cmd), "an empty command buffer ran");
  // The mesh pass's target as WeaponSkinOverTarget makes it.
  const VkImageView t1 = o.over_target(kW, kH);
  expect(t1 && o.over_target(kW, kH) == t1, "the mesh pass's target, kept while its size is the same");
  expect(o.over_target(kW / 2, kH / 2) && o.over_image(), "made anew at another size");
  for (int i = 0; i < 4; ++i) o.end_frame();
  o.destroy();
  s.free(g);
}

// ---- What it takes ----

void time_it(Gpu& g, bf::render::features::Stamps& stamps, int rounds) {
  using Kind = bf::render::features::Stamps::Kind;
  constexpr uint32_t kSizes[][2] = {{853, 480}, {1280, 720}, {1920, 1080}, {3200, 1800}};
  const ex::SkinGunModel& thompson = ex::kSkinGuns[0];
  for (const auto& [w, h] : kSizes) {
    ex::OverlayInputs in;
    in.width = in.depth_width = w, in.height = in.depth_height = h;
    in.px = 1.2f, in.py = 1.2f * float(w) / float(h);
    // The gun: from below the eye on the right, 25 cm away, to its muzzle 97 cm away.
    const float back[3] = {0.20f, -0.17f, 0.25f};
    const float bone[12] = {1, 0, 0, back[0] - 0.0f, 0, 1, 0, back[1] - 1.226f, 0, 0, 1, back[2] - 0.146f};
    float mag[12];
    std::memcpy(mag, bone, sizeof(mag));
    for (int c = 0; c < 3; ++c) mag[c * 4 + 3] += thompson.mag_rest[c];
    const float vp[16] = {in.px, 0, 0, 0, 0, in.py, 0, 0, 0, 0, 1, -0.1f, 0, 0, 1, 0};
    std::vector<float> picture(size_t(w) * h * 4, 0.3f), over(size_t(w) * h * 4, 0.0f), depth(size_t(w) * h, kFarDepth);
    for (int i = 400; i >= 0; --i) {  // its body, 4 cm thick, the nearest part last
      const float z = back[2] + 0.72f * float(i) / 400.0f;
      const float x = (in.px * back[0] / z * 0.5f + 0.5f) * float(w), y = (0.5f - in.py * back[1] / z * 0.5f) * float(h);
      const float r = 0.04f * in.py / z * 0.5f * float(h);
      for (int py = std::max(0, int(y - r)); py < std::min(int(h), int(y + r) + 1); ++py) {
        for (int px = std::max(0, int(x - r)); px < std::min(int(w), int(x + r) + 1); ++px) {
          if (std::hypot(float(px) - x, float(py) - y) > r) continue;
          const size_t at = size_t(py) * w + size_t(px);
          depth[at] = 0.1f / z;
          const float s = 0.5f + 0.5f * std::sin(float(px) * 0.21f + float(py) * 0.13f);
          over[at * 4] = 0.15f * s, over[at * 4 + 1] = 0.35f * s, over[at * 4 + 2] = 0.9f * s, over[at * 4 + 3] = 1.0f;
        }
      }
    }
    TestImage color, deep, light;
    if (!upload_half(g, color, w, h, picture) || !upload(g, deep, w, h, VK_FORMAT_D32_SFLOAT, 4, depth.data()) ||
        !upload_half(g, light, w, h, over))
      return;
    std::printf("%u x %u\n", w, h);
    for (const bool smoke : {true, false}) {
      ex::SkinOverlay o;
      std::string error;
      if (!o.create(*g.device, *g.allocator, &error)) return;
      ex::OverlaySettings settings;
      settings.fx = smoke ? 1.0f : 0.0f;
      o.set_settings(settings);
      ex::SkinStorm storm;
      struct Row {
        std::string name;
        std::vector<double> ms;
      };
      std::vector<Row> rows;
      std::vector<double> ms, all;
      constexpr int kWarm = 400;  // (the smoke comes out in some seconds)
      for (int r = 0; r < kWarm + rounds; ++r) {
        const double clock = 50.0 + double(r) / 60.0, micros = 2e6 + double(r) * 1e6 / 60.0;
        storm.gun_frame(bone, mag, vp, in.px, in.py, nullptr, clock, micros);
        stamps.set_on(r >= kWarm);
        stamps.reset(*g.pool);
        const VkCommandBuffer cmd = g.pool->begin();
        image_barrier(g, cmd, color.image.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        o.draw(cmd, color.view, VK_FORMAT_R16G16B16A16_SFLOAT, deep.view, light.view, in, storm, clock, micros);
        image_barrier(g, cmd, color.image.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        run(g, cmd);
        o.end_frame();
        if (r < kWarm) continue;
        stamps.read(ms);
        const auto& pieces = stamps.pieces();
        double sum = 0.0;
        size_t row = 0;
        for (size_t i = 0; i < ms.size() && i < pieces.size(); ++i) {
          sum += ms[i];
          if (pieces[i].kind == Kind::kBetween || pieces[i].kind == Kind::kStart) continue;
          if (row == rows.size()) {
            const char* const kind = pieces[i].kind == Kind::kPass ? "pass" : pieces[i].kind == Kind::kDispatch ? "dispatch" : "copy";
            rows.push_back({std::string(kind) + " " + std::to_string(pieces[i].width) + " x " + std::to_string(pieces[i].height), {}});
          }
          rows[row++].ms.push_back(ms[i]);
        }
        all.push_back(sum);
      }
      rows.push_back({"all of it", all});
      std::printf("  %s:", smoke ? "with the smoke" : "without it");
      for (Row& row : rows) {
        std::sort(row.ms.begin(), row.ms.end());
        std::printf(" %s %.4f (%.4f);", row.name.c_str(), row.ms.front(), row.ms[row.ms.size() / 2]);
      }
      std::printf("\n");
      g.device->wait_idle();
      o.destroy();
    }
    free_image(g, color), free_image(g, deep), free_image(g, light);
  }
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  bool validation = true;
  int32_t index = -1;
  int time = 0;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--no-validation")) validation = false;
    else if (!std::strcmp(argv[i], "--device") && i + 1 < argc) index = int32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--time") && i + 1 < argc) time = std::atoi(argv[++i]);
  }
  test_host();
  Instance instance;
  InstanceConfig ic;
  other_card(ic);
  ic.application = "bf weapon skin overlay test";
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
    test_light(g);
    test_particles(g);
    test_bolts(g);
    test_draw(g);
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
