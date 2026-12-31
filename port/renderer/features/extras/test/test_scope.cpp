// The test of the picture in picture scope on our backend (task T-0214): the host rules against values worked out from
// NativeXRenderer's text by hand, and the passes on our own Vulkan device with no window, read back against a model
// of NativeXRenderer's pixel shader (scope.h kPixel) written here in C++.
//
// - The lens's square; the reticle's test and its clip.
// - On the GPU, a remembered view of one colour and a scope pass picture of another, the same camera: every pixel of
//   the result as the model has it (the lens, its darker edge, the rim, the world around darkened), within 2 levels.
//   With the first person weapon left out of the remembered view by its depth: the world around still the world's
//   colour (the gap filled from the coarser levels). With nothing remembered: the world around black. With the debug
//   switch: red. The camera turned half a field of view to the side: the world around shifted, so the remembered
//   view's left and right halves change places at the expected columns.
// - With the Khronos layer on when the PC has it: no message from it.
//
// Usage: test_scope [--no-validation] [--device N]
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../../../draw/test/other_card.h"
#include "../scope.h"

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

// A quad's corners at -1 and 1, big endian, `stride` bytes a vertex (the rest of each vertex 0x7F bytes).
std::vector<uint8_t> quad(uint32_t stride) {
  const float corners[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
  std::vector<uint8_t> v(size_t(stride) * 4, 0x7F);
  for (int k = 0; k < 4; ++k) {
    for (int i = 0; i < 2; ++i) {
      uint32_t w;
      std::memcpy(&w, &corners[k][i], 4);
      for (int b = 0; b < 4; ++b) v[size_t(k) * stride + i * 4 + b] = uint8_t(w >> (24 - 8 * b));
    }
  }
  return v;
}

void set_register(std::vector<float>& regs, ex::HudDraw& d, uint32_t r, float x, float y, float z, float w) {
  regs[r * 4 + 0] = x, regs[r * 4 + 1] = y, regs[r * 4 + 2] = z, regs[r * 4 + 3] = w;
  d.float_bitmap[r >> 6] |= uint64_t(1) << (r & 63);
}

bool close_to(const double (&e)[4], double x0, double x1, double y0, double y1) {
  return std::fabs(e[0] - x0) < 1e-6 && std::fabs(e[1] - x1) < 1e-6 && std::fabs(e[2] - y0) < 1e-6 &&
         std::fabs(e[3] - y1) < 1e-6;
}

// DrawPath::HudClipExtent and InlineExtent on cases worked out by hand from draw.cpp's lines.
void test_hud_extent() {
  const std::vector<uint8_t> v = quad(16);
  float f[4];
  expect(ex::inline_extent(v.data(), uint32_t(v.size()), 4, f) && f[0] == -1 && f[1] == 1 && f[2] == -1 && f[3] == 1,
         "the inline extent of a quad, big endian");
  expect(!ex::inline_extent(v.data(), uint32_t(v.size()), 0, f), "no extent with a count of 0");
  expect(!ex::inline_extent(v.data(), 31, 4, f), "no extent with fewer than 8 bytes a vertex");
  expect(!ex::inline_extent(nullptr, 64, 4, f), "no extent with no vertices");

  std::vector<float> regs(256 * 4, 0.0f);
  ex::HudDraw d;
  d.vertices = v.data(), d.size = uint32_t(v.size()), d.count = 4, d.registers = regs.data(), d.kept = true;
  double e[4];
  // Two rows: x' = 0.5 x + 0.25, y' = 0.1 y - 0.5.
  set_register(regs, d, 4, 0.5f, 0.0f, 9.0f, 0.25f);
  set_register(regs, d, 5, 0.0f, 0.1f, 9.0f, -0.5f);
  expect(ex::hud_clip_extent(d, e) && close_to(e, -0.25, 0.75, double(0.1f) * -1 - 0.5, double(0.1f) - 0.5),
         "placed by two rows");
  d.kept = false;
  expect(!ex::hud_clip_extent(d, e), "not placed when the constants were not kept");
  d.kept = true;
  ex::HudDraw gap = d;
  gap.float_bitmap[0] = (uint64_t(1) << 4) | (uint64_t(1) << 6);
  expect(!ex::hud_clip_extent(gap, e), "not placed by registers that do not follow each other");

  // The rows put the corners past 6 (their w is 100); the column major matrix c8, c9, c11 places them:
  // x' = 0.5 x + 0.1, y' = 0.5 y + 0.2.
  ex::HudDraw m;
  std::vector<float> regs2(256 * 4, 0.0f);
  m.vertices = v.data(), m.size = uint32_t(v.size()), m.count = 4, m.registers = regs2.data(), m.kept = true;
  set_register(regs2, m, 8, 0.5f, 0.0f, 0.0f, 100.0f);
  set_register(regs2, m, 9, 0.0f, 0.5f, 0.0f, 100.0f);
  set_register(regs2, m, 10, 0.0f, 0.0f, 0.0f, 100.0f);
  set_register(regs2, m, 11, 0.1f, 0.2f, 0.0f, 0.0f);
  expect(ex::hud_clip_extent(m, e) && close_to(e, -0.5 + double(0.1f), 0.5 + double(0.1f), -0.5 + double(0.2f),
                                           0.5 + double(0.2f)),
         "placed by the column major matrix when no two rows place it");
  // A line: no height in clip space.
  ex::HudDraw flat = d;
  std::vector<float> regs3(256 * 4, 0.0f);
  flat.registers = regs3.data();
  flat.float_bitmap[0] = 0;
  set_register(regs3, flat, 4, 0.5f, 0.0f, 0.0f, 0.0f);
  set_register(regs3, flat, 5, 0.0f, 0.0f, 0.0f, 0.3f);
  expect(!ex::hud_clip_extent(flat, e), "not placed with no height");
  // A NaN register: not placed by it.
  regs3[5 * 4 + 1] = std::nanf("");
  expect(!ex::hud_clip_extent(flat, e), "not placed through a NaN");

  ex::KeepState k;
  expect(!ex::keeps_vertex_constants(k), "the default settings by day keep no constants");
  k.hud_classify = true;
  expect(!ex::keeps_vertex_constants(k), "the HUD's classes alone keep none");
  k.aspect_box = true;
  expect(ex::keeps_vertex_constants(k), "the HUD's classes with the aspect box keep them");
  ex::KeepState each[5];
  each[0].object_motion = each[1].camera_vote = each[2].tick_interpolation = each[3].model_lamps = each[4].planar = true;
  bool all = true;
  for (const ex::KeepState& s : each) all = all && ex::keeps_vertex_constants(s);
  expect(all, "the object motion, the camera vote, tick interpolation, the model lamps and the planar each keep them");
}

void test_host() {
  int l, t, r, b;
  ex::lens_square(1920, 1080, l, t, r, b);
  expect(l == 636 && t == 216 && r == 1284 && b == 864, "the lens's square at 1920 x 1080");
  ex::lens_square(1280, 720, l, t, r, b);
  // 0.3f x 720 is 216.0000153 in floats: 360 less it is 143.99998, one pixel higher (NativeXRenderer too).
  expect(l == 424 && t == 143 && r == 856 && b == 576, "the lens's square at 1280 x 720");
  const double wide[4] = {-1.0, 1.0, -0.01, 0.01}, small[4] = {-0.1, 0.1, -0.1, 0.1}, tall[4] = {0, 0.02, -0.3, 0.3};
  expect(ex::is_reticle_piece(ex::kReticleVertex, ex::kReticlePixel, true, true, wide), "a line across is the reticle");
  expect(ex::is_reticle_piece(ex::kReticleVertex, ex::kReticlePixel, true, true, tall), "a line down is the reticle");
  expect(!ex::is_reticle_piece(ex::kReticleVertex, ex::kReticlePixel, true, true, small), "an icon is not");
  expect(!ex::is_reticle_piece(ex::kReticleVertex, ex::kReticlePixel, false, true, wide), "not of the output's size");
  expect(!ex::is_reticle_piece(ex::kReticleVertex, 1, true, true, wide), "another pixel shader");
  expect(!ex::is_reticle_piece(ex::kReticleVertex, ex::kReticlePixel, true, false, wide), "not placed");
  ex::Rect s{0, 0, 1920, 1080};
  ex::reticle_clip(s, ex::Rect{636, 216, 1284, 864});
  expect(s.left == 636 && s.top == 216 && s.right == 1284 && s.bottom == 864, "the scissor cut to the lens");
  ex::Rect away{0, 0, 100, 100};
  ex::reticle_clip(away, ex::Rect{636, 216, 1284, 864});
  expect(away.left == 636 && away.right == 636 && away.top == 216 && away.bottom == 216, "a scissor away: empty");
  ex::Rect kept{5, 6, 7, 8};
  ex::reticle_clip(kept, ex::Rect{});
  expect(kept.left == 5 && kept.top == 6 && kept.right == 7 && kept.bottom == 8, "no clip: unchanged");
  test_hud_extent();
}

struct Gpu {
  Device* device;
  Allocator* allocator;
  CommandPool* pool;
};

struct TestImage {
  Image image;
  VkImageView attachment = VK_NULL_HANDLE, sampled = VK_NULL_HANDLE;
  ex::Image state;
};

bool make_image(Gpu& g, TestImage& out, uint32_t w, uint32_t h, VkFormat format, bool depth) {
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = format;
  info.extent = {w, h, 1};
  info.mipLevels = 1;
  info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
               (depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
  if (!g.allocator->make_image(info, MemoryUse::kDevice, out.image)) return false;
  const VkImageAspectFlags all = depth ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
  auto view = [&](VkImageAspectFlags aspects, VkImageView& v) {
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = out.image.handle;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = format;
    vi.subresourceRange = {aspects, 0, 1, 0, 1};
    return g.device->fn.vkCreateImageView(g.device->handle, &vi, nullptr, &v) == VK_SUCCESS;
  };
  if (!view(all, out.attachment) || !view(depth ? VK_IMAGE_ASPECT_DEPTH_BIT : all, out.sampled)) return false;
  out.state.image = out.image.handle;
  out.state.attachment = depth ? VK_NULL_HANDLE : out.attachment;
  out.state.sampled = out.sampled;
  out.state.format = format;
  out.state.aspects = all;
  out.state.width = w, out.state.height = h;
  return true;
}

void free_image(Gpu& g, TestImage& t) {
  if (t.attachment) g.device->fn.vkDestroyImageView(g.device->handle, t.attachment, nullptr);
  if (t.sampled) g.device->fn.vkDestroyImageView(g.device->handle, t.sampled, nullptr);
  g.allocator->destroy(t.image);
  t = TestImage{};
}

void to_layout(Gpu& g, VkCommandBuffer cmd, ex::Image& s, VkImageLayout to, VkPipelineStageFlags stages,
               VkAccessFlags access) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = s.access;
  b.dstAccessMask = access;
  b.oldLayout = s.layout;
  b.newLayout = to;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = s.image;
  b.subresourceRange = {s.aspects, 0, 1, 0, 1};
  g.device->fn.vkCmdPipelineBarrier(cmd, s.stages, stages, 0, 0, nullptr, 0, nullptr, 1, &b);
  s.layout = to, s.stages = stages, s.access = access;
}

bool run(Gpu& g, VkCommandBuffer cmd) {
  const uint64_t point = g.pool->submit(cmd);
  return point && g.pool->queue().wait(point);
}

constexpr uint32_t kW = 320, kH = 180;

// The colour target filled with `left` on its left half and `right` on its right half.
void fill(Gpu& g, VkCommandBuffer cmd, TestImage& t, const float (&left)[3], const float (&right)[3]) {
  to_layout(g, cmd, t.state, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT);
  const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  VkClearColorValue c{};
  c.float32[0] = left[0], c.float32[1] = left[1], c.float32[2] = left[2], c.float32[3] = 1.0f;
  g.device->fn.vkCmdClearColorImage(cmd, t.image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &c, 1, &range);
  if (std::memcmp(left, right, sizeof(left))) {
    // The right half: a clear through a render pass of that half.
    to_layout(g, cmd, t.state, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    VkRenderingAttachmentInfo ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    ca.imageView = t.attachment;
    ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ca.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    ca.clearValue.color.float32[0] = right[0], ca.clearValue.color.float32[1] = right[1];
    ca.clearValue.color.float32[2] = right[2], ca.clearValue.color.float32[3] = 1.0f;
    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = {{int32_t(kW / 2), 0}, {kW / 2, kH}};
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &ca;
    g.device->fn.vkCmdBeginRendering(cmd, &ri);
    g.device->fn.vkCmdEndRendering(cmd);
  }
}

std::vector<uint8_t> read(Gpu& g, TestImage& t, Buffer& back) {
  VkCommandBuffer cmd = g.pool->begin();
  to_layout(g, cmd, t.state, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_TRANSFER_READ_BIT);
  VkBufferImageCopy c{};
  c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  c.imageExtent = {kW, kH, 1};
  g.device->fn.vkCmdCopyImageToBuffer(cmd, t.image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back.handle, 1, &c);
  if (!run(g, cmd)) return {};
  g.allocator->invalidate(back.memory);
  return std::vector<uint8_t>(back.data(), back.data() + size_t(kW) * kH * 4);
}

float smoothstep(float a, float b, float x) {
  const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

// kPixel for a flat zoomed picture and a flat remembered view, the same camera.
void model(uint32_t x, uint32_t y, const float (&zoom)[3], const float (&world)[3], float around_mode, float (&out)[3]) {
  const float aspect = float(kW) / float(kH);
  const float u = (float(x) + 0.5f) / float(kW), v = (float(y) + 0.5f) / float(kH);
  const float px = (u - 0.5f) * aspect, py = v - 0.5f;
  const float r = std::sqrt(px * px + py * py), R = ex::Scope::kLensRadius;
  if (r < R) {
    const float k = 1.0f - 0.35f * smoothstep(R * 0.8f, R, r);
    for (int i = 0; i < 3; ++i) out[i] = zoom[i] * k;
    return;
  }
  float c[3] = {0, 0, 0};
  if (around_mode > 1.5f) {
    out[0] = 0.9f, out[1] = 0.05f, out[2] = 0.05f;
    return;
  }
  if (around_mode > 0.5f) {
    for (int i = 0; i < 3; ++i) c[i] = world[i] * (1.0f - ex::Scope::kAround);
  }
  const float rim = 1.0f - smoothstep(R, R + ex::Scope::kRimWidth, r);
  for (int i = 0; i < 3; ++i) out[i] = c[i] + (0.015f - c[i]) * rim;
}

uint32_t compare(const std::vector<uint8_t>& got, const float (&zoom)[3], const float (&world)[3], float mode,
                 int tolerance) {
  uint32_t bad = 0;
  for (uint32_t y = 0; y < kH; ++y)
    for (uint32_t x = 0; x < kW; ++x) {
      float m[3];
      model(x, y, zoom, world, mode, m);
      const uint8_t* p = &got[(size_t(y) * kW + x) * 4];
      for (int i = 0; i < 3; ++i) bad += std::abs(int(p[i]) - int(std::lround(std::clamp(m[i], 0.0f, 1.0f) * 255.0f))) > tolerance;
    }
  return bad;
}

void test_gpu(Gpu& g) {
  TestImage composite, target, depth;
  Buffer back;
  bool ok = make_image(g, composite, kW, kH, VK_FORMAT_R8G8B8A8_UNORM, false) &&
            make_image(g, target, kW, kH, VK_FORMAT_R8G8B8A8_UNORM, false) &&
            make_image(g, depth, kW, kH, VK_FORMAT_D32_SFLOAT_S8_UINT, true) &&
            g.allocator->make_buffer(VkDeviceSize(kW) * kH * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::kReadback,
                                     back);
  expect(ok, "the test images");
  if (!ok) return;
  const float world[3] = {0.2f, 0.6f, 0.4f}, zoom[3] = {0.8f, 0.3f, 0.1f}, blue[3] = {0.1f, 0.2f, 0.9f};
  const float no_uv[2] = {1.0f, 1.0f};
  ex::ScopeCamera cam;

  auto scoped = [&](ex::Scope& scope, bool with_remember, ex::Image* weapon, const float (&left)[3],
                    const float (&right)[3], const ex::ScopeCamera& now) {
    VkCommandBuffer cmd = g.pool->begin();
    bool ok_pass = true;
    if (with_remember) {
      fill(g, cmd, composite, left, right);
      ok_pass = scope.remember(cmd, composite.state, cam, weapon, no_uv);
    }
    fill(g, cmd, target, zoom, zoom);
    ok_pass = scope.apply(cmd, target.state, now) && ok_pass;
    ok_pass = run(g, cmd) && ok_pass;
    scope.end_frame();
    return ok_pass;
  };

  std::string error;
  {
    ex::Scope scope;
    expect(scope.create(*g.device, *g.allocator, &error), "scope: create " + error);
    expect(scoped(scope, true, nullptr, world, world, cam), "scope: remember and apply");
    const uint32_t bad = compare(read(g, target, back), zoom, world, 1.0f, 2);
    std::printf("the scope against the model: %u values more than 2 apart\n", bad);
    expect(bad == 0, "the lens, its rim and the world around as the model has them");
    // The next frame, scoped again with nothing new remembered: the same.
    expect(scoped(scope, false, nullptr, world, world, cam), "scope: apply again");
    expect(compare(read(g, target, back), zoom, world, 1.0f, 2) == 0, "the world around kept while scoped");
    scope.set_debug(true);
    expect(scoped(scope, false, nullptr, world, world, cam), "scope: debug");
    expect(compare(read(g, target, back), zoom, world, 2.0f, 2) == 0, "the debug switch: red around the lens");
    scope.set_debug(false);
    expect(scope.take_applied() == 3, "three applications counted");
    g.device->wait_idle();
  }
  {
    // The first person weapon (depth 0.5, nearer than 3 m) in the lower right corner: left out, the gap filled.
    VkCommandBuffer cmd = g.pool->begin();
    to_layout(g, cmd, depth.state, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_TRANSFER_WRITE_BIT);
    const VkClearDepthStencilValue cleared{0.0f, 0};
    const VkImageSubresourceRange all{VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1};
    g.device->fn.vkCmdClearDepthStencilImage(cmd, depth.image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cleared, 1,
                                             &all);
    to_layout(g, cmd, depth.state, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
              VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
              VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    VkRenderingAttachmentInfo da{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    da.imageView = depth.attachment;
    da.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    da.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    da.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    da.clearValue.depthStencil = {0.5f, 0};
    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = {{250, 110}, {kW - 250, kH - 110}};
    ri.layerCount = 1;
    ri.pDepthAttachment = &da;
    g.device->fn.vkCmdBeginRendering(cmd, &ri);
    g.device->fn.vkCmdEndRendering(cmd);
    expect(run(g, cmd), "the weapon's depth");
    ex::Scope scope;
    expect(scope.create(*g.device, *g.allocator, &error), "scope: create");
    // The world's colour, the weapon's pixels (left out) blue.
    {
      VkCommandBuffer c2 = g.pool->begin();
      fill(g, c2, composite, world, world);
      to_layout(g, c2, composite.state, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
      VkRenderingAttachmentInfo ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
      ca.imageView = composite.attachment;
      ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      ca.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
      ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      ca.clearValue.color.float32[0] = blue[0], ca.clearValue.color.float32[1] = blue[1];
      ca.clearValue.color.float32[2] = blue[2], ca.clearValue.color.float32[3] = 1.0f;
      VkRenderingInfo r2{VK_STRUCTURE_TYPE_RENDERING_INFO};
      r2.renderArea = {{250, 110}, {kW - 250, kH - 110}};
      r2.layerCount = 1;
      r2.colorAttachmentCount = 1;
      r2.pColorAttachments = &ca;
      g.device->fn.vkCmdBeginRendering(c2, &r2);
      g.device->fn.vkCmdEndRendering(c2);
      const float uv[2] = {1.0f, 1.0f};
      expect(scope.remember(c2, composite.state, cam, &depth.state, uv), "scope: remember with the weapon's depth");
      fill(g, c2, target, zoom, zoom);
      expect(scope.apply(c2, target.state, cam), "scope: apply after the weapon");
      expect(run(g, c2), "scope: the weapon's frame");
      scope.end_frame();
    }
    const uint32_t bad = compare(read(g, target, back), zoom, world, 1.0f, 3);
    std::printf("with the weapon left out: %u values more than 3 apart from the world's colour\n", bad);
    expect(bad == 0, "the weapon left out of the world around, its gap the world's colour");
    g.device->wait_idle();
  }
  {
    ex::Scope scope;
    expect(scope.create(*g.device, *g.allocator, &error), "scope: create");
    expect(scoped(scope, false, nullptr, world, world, cam), "scope: apply with nothing remembered");
    expect(compare(read(g, target, back), zoom, world, 0.0f, 2) == 0, "nothing remembered: black around the lens");
    g.device->wait_idle();
  }
  {
    // The remembered view green on the left half and blue on the right; the camera now turned to the left by the
    // angle that puts the remembered view's middle at the right quarter of the screen (x = 0.5 in clip space).
    ex::Scope scope;
    expect(scope.create(*g.device, *g.allocator, &error), "scope: create");
    const float aspect = float(kW) / float(kH), tan_h = cam.tan_half_v * aspect;
    const float a = std::atan(0.5f * tan_h);
    ex::ScopeCamera turned;
    // Turning left by a: the right axis and the back axis turn about up (forward, -back, gains -x: to the left).
    turned.right[0] = std::cos(a), turned.right[2] = -std::sin(a);
    turned.back[0] = std::sin(a), turned.back[2] = std::cos(a);
    expect(scoped(scope, true, nullptr, world, blue, turned), "scope: turned");
    const std::vector<uint8_t> got = read(g, target, back);
    // Row 4 (above the lens): the boundary between green and blue near x = kW / 4.
    uint32_t first_blue = kW;
    for (uint32_t x = 0; x < kW; ++x) {
      const uint8_t* p = &got[(size_t(4) * kW + x) * 4];
      if (p[2] > p[1]) {
        first_blue = x;
        break;
      }
    }
    std::printf("turned: the remembered view's middle at column %u (wanted about %u)\n", first_blue, kW * 3 / 4);
    expect(first_blue + 12 >= kW * 3 / 4 && first_blue <= kW * 3 / 4 + 12, "the world around turned with the camera");
    g.device->wait_idle();
  }
  free_image(g, composite);
  free_image(g, target);
  free_image(g, depth);
  g.allocator->destroy(back);
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  bool validation = true;
  int32_t index = -1;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--no-validation")) validation = false;
    else if (!std::strcmp(argv[i], "--device") && i + 1 < argc) index = int32_t(std::atoi(argv[++i]));
  }
  test_host();
  Instance instance;
  InstanceConfig ic;
  other_card(ic);
  ic.application = "bf scope test";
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
    test_gpu(g);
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
