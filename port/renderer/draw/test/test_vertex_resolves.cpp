// The test of the vertices a resolve wrote (task T-0041, NativeXRenderer's D140): src/vertex_resolves.cpp's layout
// against its references.
//
// - tiled_offset_2d against the SDK's own texture_util::GetTiledOffset2D (taken from the SDK's util.cpp into the build
//   folder by run.py, never committed), on random coordinates, pitches and texel sizes.
// - lay_out_vertex_resolve and vertex_resolve_bytes against a model of NativeXRenderer's kMirrorWriteShader (blit.cpp):
//   one guest texel a thread, its host texel at int((x + 0.5) * scale) across and down, its offset by linear rows of
//   the pitch or by the SDK's GetTiledOffset2D, each 32 bit word swapped by the endianness, written as a host word.
//   Random layouts (the three formats, linear and tiled, every endianness, pitches of 0 and up, render scales 1, 2,
//   2.5 and others), random host texels, and random bytes already in the span (bytes no texel covers must keep them).
//   Formats other than the three must write nothing.
// - On the GPU (not with --no-gpu): the compute pass (src/vertex_writer.cpp, ../shaders/vertex_write.comp) on the same
//   kind of random layouts and texels, into a buffer of random bytes read back afterwards: the texels' bytes must be
//   lay_out_vertex_resolve's, and every other byte untouched.
// - The same pass for the rows (VertexWriter::write_rows, ../shaders/vertex_rows.comp): of a tiled layout of four floats
//   a texel, as wide as its pitch, the texels come out at the places of their bytes, which the SDK's GetTiledOffset2D
//   gives, and every other texel stays. Any other layout is refused. And ResolvedTexture's as_read: who gets the rows.
// - The counted reach.
//
// Usage: test_vertex_resolves [--seed N] [--rounds N] [--no-gpu]
#include "other_card.h"
#include "../src/vertex_resolves.h"
#include "../src/vertex_writer.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

// The SDK's GetTiledOffset2D (sdk_tiled.cc).
int32_t sdk_tiled_offset_2d(int32_t x, int32_t y, uint32_t pitch, uint32_t bytes_per_block_log2);

using namespace bf::render::draw;
namespace backend = bf::render::backend;

namespace {

int g_failures = 0;
uint64_t g_checks = 0;

bool expect(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures <= 30) std::printf("FAIL %s\n", what.c_str());
  }
  return ok;
}

struct Rng {
  uint64_t s;
  explicit Rng(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ull ^ 0xD1B54A32D192ED03ull) { next(); }
  uint64_t next() {
    uint64_t z = (s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  uint32_t below(uint32_t n) { return n ? uint32_t(next() % n) : 0; }
};

// The shader's Swap.
uint32_t model_swap(uint32_t v, uint32_t endian) {
  if (endian == 1u) return ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);
  if (endian == 2u) return (v << 24) | ((v & 0xFF00u) << 8) | ((v >> 8) & 0xFF00u) | (v >> 24);
  if (endian == 3u) return (v << 16) | (v >> 16);
  return v;
}

// kMirrorWriteShader's main for every thread, into `out` from the layout's address.
void model(const ResolvedTexture::GuestLayout& l, uint32_t words, const std::vector<uint32_t>& host, uint32_t hw,
           uint32_t hh, std::vector<uint8_t>& out, uint64_t& reach) {
  const uint32_t bpb = words == 1 ? 2 : words == 2 ? 3 : 4;
  reach = 0;
  for (uint32_t y = 0; y < l.height; ++y) {
    for (uint32_t x = 0; x < l.width; ++x) {
      const uint32_t offset = l.tiled ? uint32_t(sdk_tiled_offset_2d(int32_t(x), int32_t(y), l.pitch, bpb))
                                      : (y * l.pitch + x) * words * 4u;
      reach = std::max<uint64_t>(reach, uint64_t(offset) + words * 4u);
    }
  }
  if (out.size() < reach) out.resize(size_t(reach), 0);
  for (uint32_t y = 0; y < l.height; ++y) {
    for (uint32_t x = 0; x < l.width; ++x) {
      const int hx = int((float(x) + 0.5f) * l.scale_x), hy = int((float(y) + 0.5f) * l.scale_y);
      const uint32_t offset = l.tiled ? uint32_t(sdk_tiled_offset_2d(int32_t(x), int32_t(y), l.pitch, bpb))
                                      : (y * l.pitch + x) * words * 4u;
      for (uint32_t w = 0; w < words; ++w) {
        uint32_t v = 0;
        if (hx >= 0 && hy >= 0 && uint32_t(hx) < hw && uint32_t(hy) < hh) v = host[(size_t(hy) * hw + hx) * words + w];
        v = model_swap(v, l.endian);
        std::memcpy(out.data() + offset + 4u * w, &v, 4);
      }
    }
  }
}

void round(Rng& rng, uint32_t n) {
  // The tiling alone.
  for (int i = 0; i < 16; ++i) {
    const int32_t x = int32_t(rng.below(4096)), y = int32_t(rng.below(4096));
    const uint32_t pitch = rng.below(4) ? rng.below(4097) : rng.below(64) * 32;
    const uint32_t bpb = rng.below(5);
    expect(tiled_offset_2d(x, y, pitch, int32_t(bpb)) == sdk_tiled_offset_2d(x, y, pitch, bpb),
           "tiled offset x " + std::to_string(x) + " y " + std::to_string(y) + " pitch " + std::to_string(pitch) +
               " bpb " + std::to_string(bpb));
  }
  // A layout.
  ResolvedTexture::GuestLayout l;
  static const uint32_t kFormats[] = {36, 37, 38, 38, 38, 6, 22, 29};
  l.guest_format = kFormats[rng.below(8)];
  l.width = 1 + rng.below(rng.below(4) ? 64 : 300);
  l.height = 1 + rng.below(rng.below(4) ? 40 : 200);
  if (n % 5 == 0) l.width = 256, l.height = 32;  // the game's particle lights
  l.pitch = rng.below(3) ? ((l.width + 31) & ~31u) : l.width + rng.below(40);
  if (rng.below(8) == 0) l.pitch = 0;
  l.tiled = rng.below(2) != 0;
  l.endian = rng.below(4);
  l.valid = rng.below(16) != 0;
  static const float kScales[] = {1.0f, 2.0f, 2.5f, 3.0f, 1.5f, 2.6875f};
  l.scale_x = kScales[rng.below(6)];
  l.scale_y = rng.below(4) ? l.scale_x : kScales[rng.below(6)];
  l.address = rng.below(1u << 20) << 12;
  const uint32_t words = vertex_resolve_words(l.guest_format);
  const uint32_t hw = uint32_t(float(l.width) * l.scale_x) + rng.below(3);
  const uint32_t hh = uint32_t(float(l.height) * l.scale_y) + rng.below(3);
  std::vector<uint32_t> host(size_t(hw) * hh * (words ? words : 1));
  for (uint32_t& v : host) v = uint32_t(rng.next());
  // Bytes already there: random, of a random length.
  std::vector<uint8_t> before(rng.below(70000));
  for (uint8_t& b : before) b = uint8_t(rng.next());

  std::vector<uint8_t> ours = before;
  const uint32_t reach = lay_out_vertex_resolve(l, reinterpret_cast<const uint8_t*>(host.data()), hw, hh, ours);
  const std::string what = "round " + std::to_string(n) + " format " + std::to_string(l.guest_format) + " " +
                           std::to_string(l.width) + "x" + std::to_string(l.height) + " pitch " + std::to_string(l.pitch) +
                           (l.tiled ? " tiled" : " linear") + " endian " + std::to_string(l.endian);
  expect(reach == vertex_resolve_bytes(l), what + ": the bytes reached");
  if (!words || !l.valid) {
    expect(reach == 0 && ours == before, what + ": nothing written");
    return;
  }
  ResolvedTexture::GuestLayout m = l;
  if (!m.pitch) m.pitch = m.width;
  std::vector<uint8_t> theirs = before;
  uint64_t model_reach = 0;
  model(m, words, host, hw, hh, theirs, model_reach);
  expect(reach == model_reach, what + ": reach " + std::to_string(reach) + " model " + std::to_string(model_reach));
  if (!expect(ours == theirs, what + ": the bytes")) {
    for (size_t i = 0; i < std::min(ours.size(), theirs.size()); ++i) {
      if (ours[i] != theirs[i]) {
        std::printf("  first byte apart at %zu\n", i);
        break;
      }
    }
  }
}

// The fetch words that read a texture of 2D rows, or tiled.
void words_of(uint32_t (&w)[6], bool tiled, uint32_t pitch, uint32_t width, uint32_t height, uint32_t format, uint32_t address) {
  w[0] = 2u | (pitch >> 5) << 22 | uint32_t(tiled) << 31;
  w[1] = (address & 0xFFFFF000u) | format;
  w[2] = (width - 1) | (height - 1) << 13;
  w[3] = w[4] = 0;
  w[5] = 1u << 9;
}

void reads_round(Rng& rng) {
  VertexResolves ours;
  ResolvedTexture t;
  t.address = (1 + rng.below(9)) << 16;
  t.guest_format = 38;
  t.made = true;
  t.last_resolve = 1 + rng.below(100);
  const uint32_t width = 32 * (1 + rng.below(16)), height = 1 + rng.below(64);
  uint32_t w[6];
  words_of(w, false, width, width, height, 38, t.address);
  expect(&as_read(t, w) == &t, "no rows: the texture itself");
  t.rows = std::make_unique<ResolvedTexture>();
  t.rows->width = width, t.rows->height = height, t.rows->made = true;
  t.rows->last_resolve = t.last_resolve;
  expect(&as_read(t, w) == t.rows.get(), "a fetch in rows gets the rows");
  words_of(w, true, width, width, height, 38, t.address);
  expect(&as_read(t, w) == &t, "a tiled fetch gets the texture");
  words_of(w, false, width + 32, width, height, 38, t.address);
  expect(&as_read(t, w) == &t, "another pitch gets the texture");
  words_of(w, false, width, width, height + 1, 38, t.address);
  expect(&as_read(t, w) == &t, "another height gets the texture");
  words_of(w, false, width, width, height, 32, t.address);
  expect(&as_read(t, w) == &t, "another format gets the texture");
  words_of(w, false, width, width, height, 38, t.address);
  ++t.last_resolve;
  expect(&as_read(t, w) == &t, "rows of an older resolve are not read");

  ResolvedTexture::GuestLayout l;
  l.address = t.address, l.width = rng.below(5) ? 256 : 128, l.height = 32, l.pitch = l.width;
  l.guest_format = rng.below(6) ? 38 : 37, l.tiled = rng.below(2) != 0, l.valid = true;
  expect(ours.reach(l) == vertex_resolve_bytes(l) && ours.reach(l) == vertex_resolve_bytes(l), "the reach counted once");
}

struct Gpu {
  backend::Instance instance;
  backend::Device device;
  backend::Allocator allocator;
  backend::CommandPool pool;
  VertexWriter writer;
  bool ok = false;

  Gpu() {
    std::string error;
    backend::InstanceConfig ic;
    other_card(ic);
    ic.application = "bf vertex resolves test";
    ic.surfaces = false;
    ok = expect(instance.create(ic, &error), "instance " + error) &&
         expect(device.create(instance, backend::DeviceConfig(), &error), "device " + error) &&
         expect(allocator.create(device), "allocator") && expect(pool.create(device, device.graphics), "command pool") &&
         expect(writer.create(device, device.graphics, &error), "writer " + error);
  }
  ~Gpu() {
    if (device.handle) device.wait_idle();
    writer.destroy();
    pool.destroy();
    allocator.destroy();
    device.destroy();
    instance.destroy();
  }
};

void gpu_round(Gpu& gpu, Rng& rng, uint32_t n) {
  ResolvedTexture::GuestLayout l;
  static const uint32_t kFormats[] = {36, 37, 38, 38};
  static const float kScales[] = {1.0f, 2.0f, 2.5f, 3.0f, 1.5f, 2.6875f};
  l.guest_format = kFormats[rng.below(4)];
  l.width = 1 + rng.below(200);
  l.height = 1 + rng.below(100);
  if (n % 3 == 0) l.width = 256, l.height = 32;  // the game's particle lights
  l.pitch = rng.below(3) ? ((l.width + 31) & ~31u) : l.width + rng.below(40);
  l.tiled = rng.below(2) != 0;
  l.endian = rng.below(4);
  l.valid = true;
  l.scale_x = l.scale_y = kScales[rng.below(6)];
  l.address = rng.below(512) * 4;
  const uint32_t words = vertex_resolve_words(l.guest_format);
  const uint32_t reach = vertex_resolve_bytes(l);
  const uint32_t hw = std::max(1u, uint32_t(float(l.width) * l.scale_x)), hh = std::max(1u, uint32_t(float(l.height) * l.scale_y));
  const std::string what = "gpu round " + std::to_string(n) + " format " + std::to_string(l.guest_format) + " " +
                           std::to_string(l.width) + "x" + std::to_string(l.height) + " pitch " + std::to_string(l.pitch) +
                           (l.tiled ? " tiled" : " linear") + " endian " + std::to_string(l.endian);
  // Texels a shader reads back as they are: no NaN and no value too small for a normal float.
  std::vector<uint32_t> host(size_t(hw) * hh * words);
  for (uint32_t& v : host) {
    v = uint32_t(rng.next());
    const uint32_t exponent = (v >> 23) & 0xFF;
    if (exponent == 0 || exponent == 0xFF) v = rng.below(4) ? (v & 0x807FFFFFu) | 0x3F800000u : 0u;
  }
  const VkDeviceSize guest_bytes = l.address + reach + 4096;
  std::vector<uint8_t> before(static_cast<size_t>(guest_bytes));
  for (uint8_t& b : before) b = uint8_t(rng.next());

  backend::Buffer guest, up, back;
  backend::Image image;
  const VkFormat format = words == 1   ? VK_FORMAT_R32_SFLOAT
                          : words == 2 ? VK_FORMAT_R32G32_SFLOAT
                                       : VK_FORMAT_R32G32B32A32_SFLOAT;
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = format;
  info.extent = {hw, hh, 1};
  info.mipLevels = info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  const VkDeviceSize texels = host.size() * 4;
  const bool made =
      gpu.allocator.make_buffer(guest_bytes,
                                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                    VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                backend::MemoryUse::kDevice, guest) &&
      gpu.allocator.make_buffer(guest_bytes + texels, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, backend::MemoryUse::kUpload, up) &&
      gpu.allocator.make_buffer(guest_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, backend::MemoryUse::kReadback, back) &&
      gpu.allocator.make_image(info, backend::MemoryUse::kDevice, image);
  if (!expect(made, what + ": buffers")) return;
  const auto& fn = gpu.device.fn;
  VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  v.image = image.handle;
  v.viewType = VK_IMAGE_VIEW_TYPE_2D;
  v.format = format;
  v.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  VkImageView view = VK_NULL_HANDLE;
  expect(fn.vkCreateImageView(gpu.device.handle, &v, nullptr, &view) == VK_SUCCESS, what + ": view");
  std::memcpy(up.data(), before.data(), before.size());
  std::memcpy(up.data() + guest_bytes, host.data(), size_t(texels));
  gpu.allocator.flush(up.memory);

  VkCommandBuffer cmd = gpu.pool.begin();
  const VkBufferCopy first{0, 0, guest_bytes};
  fn.vkCmdCopyBuffer(cmd, up.handle, guest.handle, 1, &first);
  const auto move = [&](VkImageLayout from, VkImageLayout to, VkAccessFlags wrote, VkAccessFlags reads,
                        VkPipelineStageFlags before_stage, VkPipelineStageFlags after_stage) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = wrote;
    b.dstAccessMask = reads;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image.handle;
    b.subresourceRange = v.subresourceRange;
    fn.vkCmdPipelineBarrier(cmd, before_stage, after_stage, 0, 0, nullptr, 0, nullptr, 1, &b);
  };
  move(VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
       VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
  VkBufferImageCopy region{};
  region.bufferOffset = guest_bytes;
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = {hw, hh, 1};
  fn.vkCmdCopyBufferToImage(cmd, up.handle, image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  move(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
       VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
  const auto wait_for = [&](VkAccessFlags wrote, VkAccessFlags then, VkPipelineStageFlags a, VkPipelineStageFlags b) {
    VkMemoryBarrier m{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    m.srcAccessMask = wrote;
    m.dstAccessMask = then;
    fn.vkCmdPipelineBarrier(cmd, a, b, 0, 1, &m, 0, nullptr, 0, nullptr);
  };
  wait_for(VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
  expect(gpu.writer.write(cmd, view, guest.handle, guest_bytes, l, reach), what + ": recorded");
  expect(!gpu.writer.write(cmd, view, guest.handle, l.address + reach - 4, l, reach), what + ": past the buffer");
  wait_for(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
           VK_PIPELINE_STAGE_TRANSFER_BIT);
  fn.vkCmdCopyBuffer(cmd, guest.handle, back.handle, 1, &first);
  wait_for(VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
           VK_PIPELINE_STAGE_HOST_BIT);
  const uint64_t point = gpu.pool.submit(cmd);
  gpu.writer.close(point);
  if (expect(point && gpu.device.graphics.wait(point), what + ": run")) {
    gpu.allocator.invalidate(back.memory);
    std::vector<uint8_t> layout_bytes(before.begin() + l.address, before.end());
    lay_out_vertex_resolve(l, reinterpret_cast<const uint8_t*>(host.data()), hw, hh, layout_bytes);
    std::vector<uint8_t> theirs(before.begin(), before.begin() + l.address);
    theirs.insert(theirs.end(), layout_bytes.begin(), layout_bytes.end());
    if (!expect(std::memcmp(back.data(), theirs.data(), size_t(guest_bytes)) == 0, what + ": the buffer")) {
      for (size_t i = 0; i < guest_bytes; ++i) {
        if (back.data()[i] != theirs[i]) {
          std::printf("  first byte apart at %zu of %zu (the layout at %u)\n", i, size_t(guest_bytes), l.address);
          break;
        }
      }
    }
  }
  fn.vkDestroyImageView(gpu.device.handle, view, nullptr);
  gpu.allocator.destroy(image);
  gpu.allocator.destroy(back);
  gpu.allocator.destroy(up);
  gpu.allocator.destroy(guest);
}

// The rows of a tiled layout, into an image of random texels.
void rows_round(Gpu& gpu, Rng& rng, uint32_t n) {
  ResolvedTexture::GuestLayout l;
  static const float kScales[] = {1.0f, 2.0f, 2.5f, 0.5f, 1.5f, 2.6875f};
  l.guest_format = 38;
  l.width = n % 3 ? 32 * (1 + rng.below(10)) : 256;
  l.height = n % 3 ? 1 + rng.below(100) : 32;  // the game's particle lights
  l.pitch = l.width;
  l.tiled = l.valid = true;
  l.endian = rng.below(4);  // says nothing here: the texels stay numbers
  l.scale_x = l.scale_y = kScales[rng.below(6)];
  const RenderScale scale{l.scale_x, l.scale_y};
  const uint32_t hw = uint32_t(scale.host_width(l.width)), hh = uint32_t(scale.host_height(l.height));
  const std::string what = "rows round " + std::to_string(n) + " " + std::to_string(l.width) + "x" + std::to_string(l.height) +
                           " scale " + std::to_string(l.scale_x);
  const auto random = [&](size_t texels) {
    std::vector<uint32_t> v(texels * 4);
    for (uint32_t& x : v) x = (uint32_t(rng.next()) & 0x807FFFFFu) | (100 + rng.below(50)) << 23;  // a normal float
    return v;
  };
  const std::vector<uint32_t> host = random(size_t(hw) * hh), before = random(size_t(l.width) * l.height);
  backend::Buffer up, back;
  backend::Image from, to;
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = VK_FORMAT_R32G32B32A32_SFLOAT;
  info.extent = {hw, hh, 1};
  info.mipLevels = info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  VkImageCreateInfo rows_info = info;
  rows_info.extent = {l.width, l.height, 1};
  rows_info.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  const VkDeviceSize host_bytes = host.size() * 4, rows_bytes = before.size() * 4;
  if (!expect(gpu.allocator.make_buffer(host_bytes + rows_bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, backend::MemoryUse::kUpload, up) &&
                  gpu.allocator.make_buffer(rows_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, backend::MemoryUse::kReadback, back) &&
                  gpu.allocator.make_image(info, backend::MemoryUse::kDevice, from) &&
                  gpu.allocator.make_image(rows_info, backend::MemoryUse::kDevice, to),
              what + ": buffers")) {
    return;
  }
  const auto& fn = gpu.device.fn;
  const auto view_of = [&](VkImage image) {
    VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    v.image = image;
    v.viewType = VK_IMAGE_VIEW_TYPE_2D;
    v.format = info.format;
    v.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageView view = VK_NULL_HANDLE;
    expect(fn.vkCreateImageView(gpu.device.handle, &v, nullptr, &view) == VK_SUCCESS, what + ": view");
    return view;
  };
  const VkImageView source = view_of(from.handle), rows = view_of(to.handle);
  std::memcpy(up.data(), host.data(), size_t(host_bytes));
  std::memcpy(up.data() + host_bytes, before.data(), size_t(rows_bytes));
  gpu.allocator.flush(up.memory);
  VkCommandBuffer cmd = gpu.pool.begin();
  const auto move = [&](VkImage image, VkImageLayout a, VkImageLayout b, VkAccessFlags wrote, VkAccessFlags reads,
                        VkPipelineStageFlags first, VkPipelineStageFlags then) {
    VkImageMemoryBarrier m{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    m.srcAccessMask = wrote, m.dstAccessMask = reads, m.oldLayout = a, m.newLayout = b;
    m.srcQueueFamilyIndex = m.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    m.image = image;
    m.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    fn.vkCmdPipelineBarrier(cmd, first, then, 0, 0, nullptr, 0, nullptr, 1, &m);
  };
  const auto fill = [&](VkImage image, uint32_t w, uint32_t h, VkDeviceSize at) {
    move(image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
         VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkBufferImageCopy region{};
    region.bufferOffset = at;
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {w, h, 1};
    fn.vkCmdCopyBufferToImage(cmd, up.handle, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  };
  fill(from.handle, hw, hh, 0);
  move(from.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
       VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
       VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
  fill(to.handle, l.width, l.height, host_bytes);
  move(to.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_WRITE_BIT,
       VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
  expect(gpu.writer.write_rows(cmd, source, rows, l), what + ": recorded");
  ResolvedTexture::GuestLayout other = l;
  other.tiled = false;
  expect(!gpu.writer.write_rows(cmd, source, rows, other), what + ": a layout in rows already");
  other = l, other.pitch += 32;
  expect(!gpu.writer.write_rows(cmd, source, rows, other), what + ": a pitch of its own");
  other = l, other.guest_format = 37;
  expect(!gpu.writer.write_rows(cmd, source, rows, other), what + ": two floats a texel");
  move(to.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_SHADER_WRITE_BIT,
       VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
  VkBufferImageCopy out{};
  out.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  out.imageExtent = {l.width, l.height, 1};
  fn.vkCmdCopyImageToBuffer(cmd, to.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back.handle, 1, &out);
  VkMemoryBarrier m{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  m.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, m.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &m, 0, nullptr, 0, nullptr);
  const uint64_t point = gpu.pool.submit(cmd);
  gpu.writer.close(point);
  if (expect(point && gpu.device.graphics.wait(point), what + ": run")) {
    gpu.allocator.invalidate(back.memory);
    std::vector<uint32_t> theirs = before;
    for (uint32_t y = 0; y < l.height; ++y) {
      for (uint32_t x = 0; x < l.width; ++x) {
        const size_t to_texel = size_t(sdk_tiled_offset_2d(int32_t(x), int32_t(y), l.pitch, 4)) / 16;
        const uint32_t hx = uint32_t((float(x) + 0.5f) * l.scale_x), hy = uint32_t((float(y) + 0.5f) * l.scale_y);
        if (to_texel < size_t(l.width) * l.height) std::memcpy(&theirs[4 * to_texel], &host[4 * (size_t(hy) * hw + hx)], 16);
      }
    }
    expect(std::memcmp(back.data(), theirs.data(), size_t(rows_bytes)) == 0, what + ": the rows");
  }
  fn.vkDestroyImageView(gpu.device.handle, source, nullptr);
  fn.vkDestroyImageView(gpu.device.handle, rows, nullptr);
  gpu.allocator.destroy(to);
  gpu.allocator.destroy(from);
  gpu.allocator.destroy(back);
  gpu.allocator.destroy(up);
}

}  // namespace

int main(int argc, char** argv) {
  uint64_t seed = 1, rounds = 2000;
  bool gpu = true;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--no-gpu")) gpu = false;
    if (i + 1 < argc && !std::strcmp(argv[i], "--seed")) seed = std::strtoull(argv[i + 1], nullptr, 10);
    if (i + 1 < argc && !std::strcmp(argv[i], "--rounds")) rounds = std::strtoull(argv[i + 1], nullptr, 10);
  }
  Rng rng(seed);
  for (uint64_t n = 0; n < rounds; ++n) round(rng, uint32_t(n));
  for (uint64_t n = 0; n < rounds / 10; ++n) reads_round(rng);
  if (gpu) {
    Gpu g;
    for (uint64_t n = 0; g.ok && n < std::min<uint64_t>(rounds / 5, 400); ++n) gpu_round(g, rng, uint32_t(n));
    for (uint64_t n = 0; g.ok && n < std::min<uint64_t>(rounds / 5, 400); ++n) rows_round(g, rng, uint32_t(n));
  }
  std::printf("test_vertex_resolves seed %llu: %llu rounds, %llu checks, %d failures\n", (unsigned long long)seed,
              (unsigned long long)rounds, (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
