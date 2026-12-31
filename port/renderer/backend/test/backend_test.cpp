// The test program of the backend core (task T-0153). It makes the device, buffers and an image, records a clear
// and copies, submits, waits on the host points and reads back the expected bytes. It runs the same with
// timeline semaphores and with host fences only, on the transfer queue too, through the frame ring and the
// staging ring, binds the parts of a sparse buffer, and makes a swap chain on a hidden window and rebuilds it after a
// resize.
//
// Usage: backend_test [--no-validation] [--no-window] [--fifo] [--device N] [--one-queue] [--no-ask]
// Exit code 0 when every check passed. The windows it makes are never shown.
#include "../../../platform/core/thread_name.h"
#include "../trail.h"
#include "../backend.h"
#include "../later.h"
#include "../places.h"
#include "../pretend.h"
#include "../watch.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h>

#include "../../../platform/core/own_threads.h"
#elif defined(BF_VK_XCB)
#include <xcb/xcb.h>
#endif

using namespace bf::render::backend;

int test_pool(int& failed);  // pool_test.cpp

namespace {

int g_failures = 0;
int g_checks = 0;

void expect(bool ok, const char* what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::printf("FAIL %s\n", what);
  }
}

uint8_t pattern(uint32_t seed, size_t i) { return uint8_t((i * 7u + seed * 13u + (i >> 8) * 3u) & 0xFFu); }

void barrier_buffer(Device& d, VkCommandBuffer cb, VkBuffer buffer, VkAccessFlags from, VkAccessFlags to,
                    VkPipelineStageFlags from_stage, VkPipelineStageFlags to_stage) {
  VkBufferMemoryBarrier b{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
  b.srcAccessMask = from;
  b.dstAccessMask = to;
  b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.buffer = buffer;
  b.offset = 0;
  b.size = VK_WHOLE_SIZE;
  d.fn.vkCmdPipelineBarrier(cb, from_stage, to_stage, 0, 0, nullptr, 1, &b, 0, nullptr);
}

void barrier_image(Device& d, VkCommandBuffer cb, VkImage image, VkImageLayout from_layout, VkImageLayout to_layout,
                   VkAccessFlags from, VkAccessFlags to, VkPipelineStageFlags from_stage,
                   VkPipelineStageFlags to_stage) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = from;
  b.dstAccessMask = to;
  b.oldLayout = from_layout;
  b.newLayout = to_layout;
  b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = image;
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  d.fn.vkCmdPipelineBarrier(cb, from_stage, to_stage, 0, 0, nullptr, 0, nullptr, 1, &b);
}

constexpr VkPipelineStageFlags kTransfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
constexpr VkPipelineStageFlags kHost = VK_PIPELINE_STAGE_HOST_BIT;

// The rule of the physical device choice, on made up lists.
void test_choice() {
  using T = VkPhysicalDeviceType;
  const T discrete = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU, integrated = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU,
          virt = VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU, cpu = VK_PHYSICAL_DEVICE_TYPE_CPU,
          other = VK_PHYSICAL_DEVICE_TYPE_OTHER;
  using Order = std::vector<int32_t>;
  auto order = [](std::vector<Candidate> cards, int32_t wanted) { return order_physical_devices(cards, wanted); };
  expect(order({{integrated, true}, {discrete, true}}, -1) == Order{1, 0}, "choice: discrete before integrated");
  expect(order({{discrete, true}, {discrete, true}}, -1) == Order{0, 1}, "choice: the first of the best type");
  expect(order({{cpu, true}, {integrated, false}, {virt, true}}, -1) == Order{2, 0},
         "choice: a device without graphics and compute is skipped");
  expect(order({{integrated, true}, {discrete, true}}, 0) == Order{0, 1}, "choice: vulkan_device is taken");
  expect(order({{integrated, true}, {discrete, true}}, 5) == Order{1, 0}, "choice: an index out of range is ignored");
  expect(order({{integrated, true}, {discrete, false}}, 1) == Order{0},
         "choice: an index without graphics and compute is ignored");
  expect(order({{cpu, false}}, -1).empty(), "choice: none usable");
  expect(order({}, -1).empty(), "choice: no device");
  expect(order({{cpu, true}, {other, true}}, -1) == Order{0, 1}, "choice: other types keep the first");
  expect(order({{discrete, true, true}, {integrated, true}, {integrated, true, true}, {cpu, true}}, -1) ==
             Order{1, 3, 0, 2},
         "choice: Microsoft's Vulkan on Direct3D 12 comes last");
  expect(order({{discrete, true, true}, {discrete, true}}, 0) == Order{0, 1}, "choice: unless a player names it");
}

// Cards in front of the real one that cannot be used: the start goes on with the next one.
struct Cards {
  PFN_vkEnumeratePhysicalDevices enumerate = nullptr;
  PFN_vkCreateDevice create = nullptr;
  PFN_vkGetPhysicalDeviceProperties properties = nullptr;
  uint32_t more = 0;         // so many more cards in front
  int makes_none = 0;        // so many vkCreateDevice fail
  bool all_too_old = false;  // Vulkan 1.0 alone
  uint32_t samplers = 0;     // for one stage, 0 for the card's own
} g_cards;
VKAPI_ATTR VkResult VKAPI_CALL more_cards(VkInstance instance, uint32_t* count, VkPhysicalDevice* out) {
  std::vector<VkPhysicalDevice> list(16);
  uint32_t all = uint32_t(list.size());
  g_cards.enumerate(instance, &all, list.data());
  list.resize(std::min(all, 1u));  // the PC's first card alone: with two of them "none makes a device" would find the second
  list.insert(list.begin(), g_cards.more, VkPhysicalDevice(list.at(0)));
  if (out) std::copy_n(list.begin(), *count, out);
  else *count = uint32_t(list.size());
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL makes_none(VkPhysicalDevice card, const VkDeviceCreateInfo* info,
                                          const VkAllocationCallbacks* callbacks, VkDevice* out) {
  if (g_cards.makes_none > 0) {
    --g_cards.makes_none;
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  return g_cards.create(card, info, callbacks, out);
}
VKAPI_ATTR void VKAPI_CALL old_card(VkPhysicalDevice card, VkPhysicalDeviceProperties* out) {
  g_cards.properties(card, out);
  if (g_cards.all_too_old) out->apiVersion = VK_API_VERSION_1_0;
  if (g_cards.samplers) out->limits.maxPerStageDescriptorSamplers = g_cards.samplers;
}

void test_core(Device& device, const char* label);

void test_next_card(Instance& instance) {
  std::printf("-- cards that cannot be used\n");
  const Functions real = instance.fn;
  g_cards.enumerate = real.vkEnumeratePhysicalDevices;
  g_cards.create = real.vkCreateDevice;
  g_cards.properties = real.vkGetPhysicalDeviceProperties;
  instance.fn.vkEnumeratePhysicalDevices = more_cards;
  instance.fn.vkCreateDevice = makes_none;
  instance.fn.vkGetPhysicalDeviceProperties = old_card;
  std::string error;
  DeviceConfig dc;
  {
    Device device;
    g_cards.more = 2, g_cards.makes_none = 2;
    expect(device.create(instance, dc, &error), "two cards make no device: the third is taken");
    expect(device.physical_index == 2 && device.handle && device.graphics.valid(), "and it works");
    if (device.handle) test_core(device, "the third card");
  }
  {
    Device device;
    g_cards.makes_none = 1;
    dc.index = 1;
    expect(device.create(instance, dc, &error) && device.physical_index == 0,
           "the one that vulkan_device names makes no device: the best of the others");
    dc.index = -1;
  }
  {
    Device device;
    error.clear();
    g_cards.makes_none = 3;
    expect(!device.create(instance, dc, &error) && !device.handle && device.physical_index == -1,
           "none makes a device: it says so");
    expect(error.find("VK_ERROR_INITIALIZATION_FAILED") != std::string::npos, "with the reason of the first");
    expect(g_cards.makes_none == 0, "every card was tried");
    expect(device.create(instance, dc, &error) && device.physical_index == 0, "the same object works after it");
  }
  {
    Device device;
    g_cards.all_too_old = true;
    expect(!device.create(instance, dc, &error) && error.find("only 1.0") != std::string::npos,
           "drivers that are too old");
    g_cards.all_too_old = false;
  }
  // A card with fewer samplers for one stage than our largest layout: it is taken, and the log says so. With as many: no word.
  for (const uint32_t samplers : {16u, kMostSamplers}) {
    static std::string said;
    said.clear();
    set_log([](int, const char* text) { said += text; });
    Device device;
    g_cards.samplers = samplers;
    const bool made = device.create(instance, dc, &error);
    set_log(nullptr);
    expect(made && (said.find("allows 16 samplers for one stage and the weather's fog asks for 42") != std::string::npos) ==
                       (samplers < kMostSamplers),
           "a card with few samplers: a line in the log, and none without need");
  }
  g_cards.samplers = 0;
  instance.fn = real;
}

// The clear and copies of the "Done when", then the transfer queue, the frame ring, the staging ring and the
// allocator.
// When a developer's program lists its memory by itself, by the numbers of a run that was five times slower than its
// twin for 80 seconds (docs/r2d/api.md, "A card that is slow for a while").
void test_slow_card() {
  using Look = SlowCard::Look;
  {
    SlowCard card;
    expect(card.take(41.2, 11.9) == Look::kSlow, "slow card: the run that was slow from its first seconds on");
    expect(card.take(49.9, 13.3) == Look::kNone && card.take(24.6, 7.8) == Look::kNone, "slow card: one look at it");
    expect(card.take(7.9, 6.0) == Look::kOver, "slow card: one look more behind it");
    expect(card.take(10.5, 6.0) == Look::kNone, "slow card: and then nothing");
  }
  {
    SlowCard card;
    bool quiet = true;
    for (const auto& [whole, view] : {std::pair{12.2, 5.4}, {7.5, 4.2}, {10.5, 6.0}, {15.1, 8.2}, {11.0, 7.6}, {3.4, 2.1}})
      quiet = quiet && card.take(whole, view) == Look::kNone;
    expect(quiet, "slow card: its twin at the same time was not");
    expect(card.take(1.0, 0.07) == Look::kNone && card.take(40.0, 0.0) == Look::kNone, "slow card: a menu says nothing");
    expect(card.take(30.0, 19.0) == Look::kSlow, "slow card: four times as long as at the best of its times");
    expect(card.take(30.0, 24.0) == Look::kNone, "slow card: a little less of it is not the end");
    expect(card.take(12.0, 8.0) == Look::kOver, "slow card: half of it is");
  }
  {
    SlowCard card;
    int looks = 0;
    for (int i = 0; i < 100; ++i) looks += card.take(i % 2 ? 4.0 : 30.0, 3.0) == Look::kSlow;
    expect(looks == 4, "slow card: four looks in a run and no more");
  }
}

// What the program holds, in words, and the speed of each block.
void test_places(Device& device) {
  Allocator allocator;
  expect(allocator.create(device), "places: an allocator");
  Buffer buffer;
  Image drawn, layers, texture;
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = VK_FORMAT_R16G16B16A16_SFLOAT;
  info.extent = {640, 360, 1};
  info.mipLevels = info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  bool made = allocator.make_image(info, MemoryUse::kDevice, drawn);
  info.arrayLayers = 3;
  info.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  made = made && allocator.make_image(info, MemoryUse::kDevice, layers);
  info.arrayLayers = 1;
  info.format = VK_FORMAT_R8G8B8A8_UNORM;
  info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  made = made && allocator.make_image(info, MemoryUse::kDevice, texture);
  made = made && allocator.make_buffer(VkDeviceSize(8) << 20, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                                       VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::kDevice, buffer);
  expect(made, "places: three images and a buffer");
  // A driver may give a later image the handle of one that is gone. Its number is another one.
  const uint64_t number = texture.serial;
  allocator.destroy(texture);
  expect(allocator.make_image(info, MemoryUse::kDevice, texture) && number && texture.serial > number,
         "places: the number of an image comes once");
  const std::string told = places_told(device, allocator, true);
  bool can = false;  // memory that only the card sees is what the list looks at; a chip in a processor has none
  for (uint32_t t = 0; t < device.memory.memoryTypeCount; ++t) {
    const VkMemoryPropertyFlags f = device.memory.memoryTypes[t].propertyFlags;
    can = can || ((f & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) && !(f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT));
  }
  const auto has = [&told](const std::string& words) { return told.find(words) != std::string::npos; };
  // A row to its end. On a card that other programs have filled, the driver can put a block outside, and its rows say so.
  const auto row = [&has](const std::string& words) { return has(words + "\n") || has(words + ", "); };
  if (can) {
    expect(has("3 blocks hold 192 MB of the card's memory"), "places: a block of 64 MB for each kind");
    expect(row("1  drawn into 640x360 format 97, 1 samples"), "places: what is drawn into, with its size");
    expect(row("1  written 640x360 format 97, 1 samples, layers"), "places: what a compute shader writes");
    expect(row("1  textures") && row("1  buffer of 8 MB"), "places: the textures and the buffer");
    expect(has("block of   64 MB,") && has("   2 pieces,") && has("   1 pieces,"), "places: each block and its speed");
    expect(places_told(device, allocator).find("block of") == std::string::npos, "places: without the blocks");
  } else {
    expect(has("could not be looked at"), "places: a chip in a processor has no memory of its own to look at");
  }
  std::printf("-- places: %s", told.c_str());
  allocator.destroy(drawn);
  allocator.destroy(layers);
  allocator.destroy(texture);
  allocator.destroy(buffer);
}

void test_core(Device& device, const char* label) {
  std::printf("-- %s: %s, %s\n", label, device.properties.deviceName,
              device.graphics.timeline ? "timeline semaphores" : "host fences");
  const Functions& fn = device.fn;
  Allocator allocator;
  expect(allocator.create(device), "allocator");
  Queue& queue = device.graphics;

  constexpr VkDeviceSize kBytes = 64 * 1024;
  constexpr uint32_t kSide = 64;
  constexpr VkDeviceSize kImageBytes = kSide * kSide * 4;
  constexpr uint32_t kPatch = 16, kPatchX = 8, kPatchY = 24;

  Staging staging;
  expect(staging.create(allocator, queue, 1 << 20), "staging ring");
  Buffer gpu, back_a, back_b;
  expect(allocator.make_buffer(kBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                               MemoryUse::kDevice, gpu),
         "device buffer");
  expect(allocator.make_buffer(kBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::kReadback, back_a),
         "readback buffer");
  expect(allocator.make_buffer(kImageBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::kReadback, back_b),
         "image readback buffer");
  expect(back_a.data() && back_b.data(), "readback buffers are mapped");

  VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  image_info.imageType = VK_IMAGE_TYPE_2D;
  image_info.format = VK_FORMAT_R8G8B8A8_UNORM;
  image_info.extent = {kSide, kSide, 1};
  image_info.mipLevels = 1;
  image_info.arrayLayers = 1;
  image_info.samples = VK_SAMPLE_COUNT_1_BIT;
  image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
  image_info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  Image image;
  expect(allocator.make_image(image_info, MemoryUse::kDevice, image), "image");
  if (!gpu.handle || !back_a.handle || !back_b.handle || !image.handle || !back_a.data() || !back_b.data()) return;

  Staging::Slice upload, patch;
  expect(staging.reserve(kBytes, 256, upload), "staging reserve");
  expect(staging.reserve(kPatch * kPatch * 4, 256, patch), "staging reserve of the patch");
  for (VkDeviceSize i = 0; i < kBytes; ++i) upload.data[i] = pattern(1, size_t(i));
  for (VkDeviceSize i = 0; i < patch.size; ++i) patch.data[i] = pattern(2, size_t(i));
  std::memset(back_a.data(), 0xCD, size_t(kBytes));
  std::memset(back_b.data(), 0xCD, size_t(kImageBytes));
  allocator.flush(back_a.memory);
  allocator.flush(back_b.memory);

  CommandPool pool;
  expect(pool.create(device, queue), "command pool");
  VkCommandBuffer cb = pool.begin();
  expect(cb != VK_NULL_HANDLE, "command buffer");
  if (!cb) return;
  // Buffer: staging to the device buffer, then to the readback buffer.
  VkBufferCopy copy{upload.offset, 0, kBytes};
  fn.vkCmdCopyBuffer(cb, upload.buffer, gpu.handle, 1, &copy);
  barrier_buffer(device, cb, gpu.handle, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, kTransfer, kTransfer);
  copy = {0, 0, kBytes};
  fn.vkCmdCopyBuffer(cb, gpu.handle, back_a.handle, 1, &copy);
  // Image: a clear, a patch copied in, the whole image copied out.
  barrier_image(device, cb, image.handle, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, kTransfer);
  VkClearColorValue color{};
  const uint8_t clear_bytes[4] = {0x12, 0x34, 0x56, 0x78};
  for (int c = 0; c < 4; ++c) color.float32[c] = float(clear_bytes[c]) / 255.0f;
  const VkImageSubresourceRange whole{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  fn.vkCmdClearColorImage(cb, image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &whole);
  barrier_image(device, cb, image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, kTransfer, kTransfer);
  VkBufferImageCopy region{};
  region.bufferOffset = patch.offset;
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageOffset = {int32_t(kPatchX), int32_t(kPatchY), 0};
  region.imageExtent = {kPatch, kPatch, 1};
  fn.vkCmdCopyBufferToImage(cb, patch.buffer, image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  barrier_image(device, cb, image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, kTransfer, kTransfer);
  region = VkBufferImageCopy{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = {kSide, kSide, 1};
  fn.vkCmdCopyImageToBuffer(cb, image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back_b.handle, 1, &region);
  barrier_buffer(device, cb, back_a.handle, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, kTransfer, kHost);
  barrier_buffer(device, cb, back_b.handle, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, kTransfer, kHost);
  const uint64_t point = pool.submit(cb);
  staging.close(point);
  expect(point == queue.mark() && point > 0, "the submit has the queue's last point");
  expect(queue.wait(point), "wait on the host point");
  expect(queue.passed(point), "the point has passed after the wait");
  allocator.invalidate(back_a.memory);
  allocator.invalidate(back_b.memory);

  size_t wrong = 0;
  for (VkDeviceSize i = 0; i < kBytes; ++i) wrong += back_a.data()[i] != pattern(1, size_t(i));
  expect(wrong == 0, "buffer copy: the bytes read back are the bytes uploaded");
  wrong = 0;
  for (uint32_t y = 0; y < kSide; ++y)
    for (uint32_t x = 0; x < kSide; ++x)
      for (uint32_t c = 0; c < 4; ++c) {
        const bool in = x >= kPatchX && x < kPatchX + kPatch && y >= kPatchY && y < kPatchY + kPatch;
        const uint8_t want = in ? pattern(2, size_t(((y - kPatchY) * kPatch + (x - kPatchX)) * 4 + c)) : clear_bytes[c];
        wrong += back_b.data()[(y * kSide + x) * 4 + c] != want;
      }
  expect(wrong == 0, "image clear and copies: the bytes read back are the clear colour and the patch");
  std::printf("   clear and copy: %zu wrong bytes\n", wrong);

  // Points: one never submitted is refused at once; 0 has always passed.
  expect(!queue.wait(queue.mark() + 1, 0), "a wait for a point never submitted fails");
  expect(queue.passed(0), "point 0 has passed");

  // The transfer queue, waiting for the graphics queue's point on the GPU (or the host, with fences only).
  Queue& up = device.upload_queue();
  if (&up != &queue) {
    CommandPool transfer_pool;
    expect(transfer_pool.create(device, up), "transfer command pool");
    Buffer src, dst;
    allocator.make_buffer(4096, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, MemoryUse::kUpload, src);
    allocator.make_buffer(4096, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::kReadback, dst);
    expect(src.data() && dst.data(), "transfer buffers");
    if (src.data() && dst.data()) {
      for (size_t i = 0; i < 4096; ++i) src.data()[i] = pattern(3, i);
      allocator.flush(src.memory);
      VkCommandBuffer t = transfer_pool.begin();
      VkBufferCopy c{0, 0, 4096};
      fn.vkCmdCopyBuffer(t, src.handle, dst.handle, 1, &c);
      barrier_buffer(device, t, dst.handle, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, kTransfer, kHost);
      const Queue::Wait after = queue.after(point, kTransfer);
      const uint64_t tp = transfer_pool.submit(t, &after, 1);
      expect(tp > 0 && up.wait(tp), "transfer queue submit and wait");
      allocator.invalidate(dst.memory);
      wrong = 0;
      for (size_t i = 0; i < 4096; ++i) wrong += dst.data()[i] != pattern(3, i);
      expect(wrong == 0, "transfer queue copy: the bytes read back are the bytes uploaded");
      std::printf("   transfer queue (family %u): %zu wrong bytes\n", up.family, wrong);
    }
    transfer_pool.destroy();
    allocator.destroy(src);
    allocator.destroy(dst);
  } else {
    std::printf("   no transfer queue on this device: uploads use the graphics queue\n");
  }

  // The frame ring: two frames in flight, each fills a buffer with its number and copies it out.
  {
    FrameRing frames;
    expect(frames.create(device, queue, 2), "frame ring");
    Buffer target, out;
    allocator.make_buffer(256, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::kDevice,
                          target);
    allocator.make_buffer(256 * 8, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::kReadback, out);
    uint64_t last = 0;
    bool rising = true;
    for (uint32_t f = 0; f < 8; ++f) {
      VkCommandBuffer a = frames.begin();
      VkCommandBuffer b = frames.extra();
      if (!a || !b) {
        expect(false, "frame ring buffers");
        break;
      }
      if (f) barrier_buffer(device, a, target.handle, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                            kTransfer, kTransfer);
      fn.vkCmdFillBuffer(a, target.handle, 0, 256, 0x01010101u * (f + 1));
      // The second buffer of the frame runs after the first: its copy sees the fill.
      barrier_buffer(device, b, target.handle, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, kTransfer,
                     kTransfer);
      VkBufferCopy c{0, 256 * f, 256};
      fn.vkCmdCopyBuffer(b, target.handle, out.handle, 1, &c);
      barrier_buffer(device, b, out.handle, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, kTransfer, kHost);
      const uint64_t p = frames.submit();
      rising = rising && p > last;
      last = p;
    }
    expect(rising, "frame points rise");
    expect(queue.wait(last), "wait for the last frame");
    allocator.invalidate(out.memory);
    wrong = 0;
    for (uint32_t f = 0; f < 8; ++f)
      for (uint32_t i = 0; i < 256; ++i) wrong += out.data()[256 * f + i] != uint8_t(f + 1);
    expect(wrong == 0, "frame ring: each frame's copy holds its own fill");
    std::printf("   frame ring: 8 frames, %llu waits, %zu wrong bytes\n", (unsigned long long)frames.waits(), wrong);
    frames.destroy();
    allocator.destroy(target);
    allocator.destroy(out);
  }

  // The staging ring wraps: a 4 KiB ring, 40 pieces of 1000 bytes, each copied out on its own submit.
  {
    Staging ring;
    expect(ring.create(allocator, queue, 4096), "small staging ring");
    Buffer out;
    allocator.make_buffer(1000 * 40, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::kReadback, out);
    bool reserved = true;
    for (uint32_t i = 0; i < 40; ++i) {
      Staging::Slice s;
      if (!ring.reserve(1000, 256, s)) {
        reserved = false;
        break;
      }
      for (uint32_t k = 0; k < 1000; ++k) s.data[k] = pattern(10 + i, k);
      VkCommandBuffer c = pool.begin();
      VkBufferCopy r{s.offset, 1000 * VkDeviceSize(i), 1000};
      fn.vkCmdCopyBuffer(c, s.buffer, out.handle, 1, &r);
      barrier_buffer(device, c, out.handle, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, kTransfer, kHost);
      ring.close(pool.submit(c));
    }
    expect(reserved, "staging ring reserves while it wraps");
    Staging::Slice too_big;
    expect(!ring.reserve(8192, 4, too_big), "a piece larger than the ring is refused");
    queue.wait(queue.mark());
    allocator.invalidate(out.memory);
    wrong = 0;
    for (uint32_t i = 0; i < 40; ++i)
      for (uint32_t k = 0; k < 1000; ++k) wrong += out.data()[1000 * i + k] != pattern(10 + i, k);
    expect(wrong == 0, "staging ring: every piece arrived");
    std::printf("   staging ring: 40 pieces in 4096 bytes, %llu waits, %zu wrong bytes\n",
                (unsigned long long)ring.waits(), wrong);
    ring.destroy();
    allocator.destroy(out);
  }

  // The allocator: many buffers of random sizes, freed in random order, never overlapping.
  {
    std::mt19937 rng(1943);
    std::vector<Buffer> live;
    bool made = true;
    for (int round = 0; round < 3; ++round) {
      for (int i = 0; i < 150; ++i) {
        Buffer b;
        const VkDeviceSize size = 256 + rng() % (2u << 20);
        const MemoryUse use = (i % 3 == 0) ? MemoryUse::kUpload : (i % 3 == 1) ? MemoryUse::kDevice : MemoryUse::kReadback;
        if (!allocator.make_buffer(size, VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, use, b)) {
          made = false;
          continue;
        }
        live.push_back(b);
      }
      std::shuffle(live.begin(), live.end(), rng);
      for (size_t i = 0; i < live.size() / 2; ++i) allocator.destroy(live[i]);
      live.erase(live.begin(), live.begin() + std::ptrdiff_t(live.size() / 2));
    }
    Buffer big;
    made = made && allocator.make_buffer(VkDeviceSize(40) << 20, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::kDevice, big);
    if (big.handle) live.push_back(big);
    expect(made, "allocator: every buffer was made");
    size_t overlaps = 0;
    for (size_t i = 0; i < live.size(); ++i)
      for (size_t j = i + 1; j < live.size(); ++j) {
        const Allocation& a = live[i].memory;
        const Allocation& b = live[j].memory;
        if (a.memory == b.memory && a.offset < b.offset + b.size && b.offset < a.offset + a.size) ++overlaps;
      }
    expect(overlaps == 0, "allocator: no two live allocations overlap");
    const Allocator::Stats during = allocator.stats();
    for (Buffer& b : live) allocator.destroy(b);
    live.clear();
    std::printf("   allocator: %llu live allocations in %llu blocks (%llu own), %zu overlaps\n",
                (unsigned long long)during.allocations, (unsigned long long)during.blocks,
                (unsigned long long)during.dedicated, overlaps);
    expect(during.dedicated >= 1, "allocator: a large buffer gets memory of its own");
  }

  pool.destroy();
  staging.destroy();
  allocator.destroy(gpu);
  allocator.destroy(back_a);
  allocator.destroy(back_b);
  allocator.destroy(image);
  const Allocator::Stats after = allocator.stats();
  expect(after.allocations == 0 && after.used_bytes == 0, "allocator: everything freed");
  allocator.destroy();
}

// A sparse buffer: its parts get memory through the queue, while the card still works on earlier submits. A part with
// memory holds what was written, a part without reads as zeros, and what is bound for a submit is there in that submit.
// A submit that waits for something nobody tells: the log says once what everything is at, and once that it goes on.
std::mutex g_said_lock;
std::string g_said;
void hear(int level, const char* text) {
  const std::lock_guard<std::mutex> hold(g_said_lock);
  g_said += text;
  g_said += '\n';
  std::printf("   [%d] %s\n", level, text);
}

PFN_vkQueueBindSparse g_real_bind = nullptr;
VKAPI_ATTR VkResult VKAPI_CALL bind_and_forget(VkQueue queue, uint32_t count, const VkBindSparseInfo* infos, VkFence fence) {
  VkBindSparseInfo info = *infos;
  info.signalSemaphoreCount = 0;
  info.pNext = nullptr;
  return g_real_bind(queue, count, &info, fence);
}
VKAPI_ATTR VkResult VKAPI_CALL bind_refused(VkQueue, uint32_t, const VkBindSparseInfo*, VkFence) {
  return VK_ERROR_OUT_OF_DEVICE_MEMORY;
}
// And one that it leaves undone, for the test to do later.
VkFence g_undone = VK_NULL_HANDLE;
VkSemaphore g_undone_says = VK_NULL_HANDLE;
uint64_t g_undone_value = 0;
VKAPI_ATTR VkResult VKAPI_CALL bind_not_yet(VkQueue, uint32_t, const VkBindSparseInfo* info, VkFence fence) {
  g_undone = fence;
  g_undone_says = info->pSignalSemaphores[0];
  g_undone_value = static_cast<const VkTimelineSemaphoreSubmitInfo*>(info->pNext)->pSignalSemaphoreValues[0];
  return VK_SUCCESS;
}

// A submit that waits for a word of the program is noted until the word is given, whatever queue it is on, and no picture is
// shown meanwhile where the device refuses that (Device::open_word). The driver never sees this present.
uint32_t g_shows = 0;
VKAPI_ATTR VkResult VKAPI_CALL shows(VkQueue, const VkPresentInfoKHR*) {
  ++g_shows;
  return VK_SUCCESS;
}

void test_open_word(Device& device) {
  Functions& fn = device.fn;
  if (!device.graphics.timeline || !fn.vkSignalSemaphore) return;
  VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
  type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
  const VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type};
  VkSemaphore gate = VK_NULL_HANDLE;
  expect(fn.vkCreateSemaphore(device.handle, &info, nullptr, &gate) == VK_SUCCESS, "open word: a semaphore");
  const PFN_vkQueuePresentKHR present = std::exchange(fn.vkQueuePresentKHR, shows);
  const auto open = [&](uint64_t value) {
    const VkSemaphoreSignalInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, nullptr, gate, value};
    expect(fn.vkSignalSemaphore(device.handle, &signal) == VK_SUCCESS, "open word: the word is given");
  };
  const VkPresentInfoKHR shown{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
  uint64_t value = 0;
  for (Queue* const queue : {&device.graphics, &device.transfer}) {
    if (!queue->valid()) continue;
    CommandPool pool;
    expect(pool.create(device, *queue), "open word: a pool");
    const auto submit = [&](const Queue::Wait& wait) { return pool.submit(pool.begin(), &wait, 1); };
    for (const bool refuses : {true, false}) {
      device.refuses_open_words = refuses;
      const uint32_t before = g_shows;
      const uint64_t waits = submit({gate, ++value});
      expect(!device.open_word().empty(), "open word: a submit that waits for the program is noted");
      expect(device.graphics.present(shown) == (refuses ? VK_ERROR_VALIDATION_FAILED_EXT : VK_SUCCESS) &&
                 g_shows - before == (refuses ? 0u : 1u), refuses ? "open word: the picture is refused" : "open word: or shown");
      open(value);
      expect(device.open_word().empty(), "open word: and not once it is given");
      expect(device.graphics.present(shown) == VK_SUCCESS && g_shows - before == (refuses ? 1u : 2u), "open word: then it is shown");
      expect(queue->wait(waits), "open word: the submit is done");
      submit({gate, value});
      expect(device.open_word().empty(), "open word: a word that was given before is none");
    }
    // The point of another queue is given by its submit.
    Queue& other = queue == &device.graphics ? device.upload_queue() : device.graphics;
    if (&other != queue) {
      CommandPool others;
      expect(others.create(device, other), "open word: a pool of the other queue");
      submit(other.after(others.submit(others.begin())));
      expect(device.open_word().empty(), "open word: what another queue has in hand is none");
      queue->wait_idle();
      others.destroy();
    }
    pool.destroy();
  }
  // Once the submit is done nobody asks the semaphore any more: it may be gone.
  CommandPool pool;
  expect(pool.create(device, device.graphics), "open word: a pool");
  const Queue::Wait wait{gate, ++value};
  const uint64_t waits = pool.submit(pool.begin(), &wait, 1);
  open(value);
  expect(device.graphics.wait(waits), "open word: the last submit is done");
  fn.vkDestroySemaphore(device.handle, gate, nullptr);
  expect(device.open_word().empty(), "open word: a semaphore that is gone is not asked");
  pool.destroy();
  device.refuses_open_words = false;
  fn.vkQueuePresentKHR = present;
}

// A maker's library that takes our queue by itself (Intel's XeSS at its start): beside threads of ours that submit,
// with a submit in front of it that waits for a copy, and with one that waits for a word of the program. Each call for
// a queue is noted here, so two at once are seen. The library's own is not handed over where the queues are not held:
// that lost a submit for good on an RTX 4070 Ti.
std::atomic<int> g_in_queue{0}, g_met{0};
std::atomic<int> g_library{0};  // 1 while the library is in the queue
PFN_vkQueueSubmit g_real_submit = nullptr;
VkResult VKAPI_CALL noted_submit(VkQueue queue, uint32_t count, const VkSubmitInfo* infos, VkFence fence) {
  // Two of ours in two queues at once are allowed: what counts is somebody beside the library.
  g_in_queue.fetch_add(1);
  g_met += g_library.load();
  const VkResult made = g_real_submit(queue, count, infos, fence);
  g_in_queue.fetch_sub(1);
  return made;
}

void test_held(Device& device) {
  std::printf("-- a library's own submit to our queue\n");
  Functions& fn = device.fn;
  VkQueue theirs = VK_NULL_HANDLE;
  fn.vkGetDeviceQueue(device.handle, device.graphics.family, 0, &theirs);
  expect(theirs == device.graphics.handle, "held: a library gets the same queue");
  const VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  VkFence fence = VK_NULL_HANDLE;
  expect(fn.vkCreateFence(device.handle, &fence_info, nullptr, &fence) == VK_SUCCESS, "held: a fence");
  g_real_submit = std::exchange(fn.vkQueueSubmit, noted_submit);
  const auto library = [&](bool holds) {
    Device::Held held;
    if (holds) held = device.hold_queues();
    g_library = 1;
    g_met += g_in_queue.load() > 0;
    VkResult done = VK_SUCCESS;
    if (holds) {
      const VkSubmitInfo nothing{VK_STRUCTURE_TYPE_SUBMIT_INFO};
      done = g_real_submit(theirs, 1, &nothing, fence);
    } else {
      std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    g_library = 0;
    if (holds && done == VK_SUCCESS) done = fn.vkWaitForFences(device.handle, 1, &fence, VK_TRUE, 2'000'000'000);
    if (holds) fn.vkResetFences(device.handle, 1, &fence);
    return done == VK_SUCCESS;
  };
  for (const bool holds : {false, true}) {
    g_met = 0;
    std::atomic<bool> ends{false};
    const auto ours = [&](bool copies) {
      CommandPool pool, others;
      Queue& other = device.upload_queue();
      copies &= &other != &device.graphics;
      bool made = pool.create(device, device.graphics) && (!copies || others.create(device, other));
      uint64_t last = 0, copied = 0;
      while (made && !ends.load()) {
        Queue::Wait wait;
        if (copies) wait = other.after(copied = others.submit(others.begin()));
        made = (last = pool.submit(pool.begin(), &wait, copies)) != 0;
        if (last % 8 == 0) device.graphics.wait(last);
      }
      expect(made && device.graphics.wait(last, 2'000'000'000), "held: our own submits are done");
      if (copies) expect(other.wait(copied, 2'000'000'000), "held: and the copies");
      pool.destroy();
      if (copies) others.destroy();
    };
    std::thread draws(ours, false), copies(ours, true);
    bool all = true;
    for (int i = 0; i < 200; ++i) all &= library(holds);
    ends = true;
    draws.join();
    copies.join();
    std::printf("   %s: somebody beside the library %d times\n", holds ? "held" : "not held", g_met.load());
    expect(holds ? all && !g_met : g_met > 0, holds ? "held: nobody is beside the library, and its fence comes"
                                                    : "held: else they meet, as this test can see");
  }
  if (device.graphics.timeline && fn.vkSignalSemaphore) {
    VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    const VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type};
    VkSemaphore gate = VK_NULL_HANDLE;
    CommandPool pool;
    expect(fn.vkCreateSemaphore(device.handle, &info, nullptr, &gate) == VK_SUCCESS &&
               pool.create(device, device.graphics),
           "held: a word and a pool");
    int asked = 0;
    // The word is given only when somebody asks for the third time.
    device.graphics.set_word(
        [&] {
          if (++asked == 3) {
            const VkSemaphoreSignalInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, nullptr, gate, 1};
            fn.vkSignalSemaphore(device.handle, &signal);
          }
          return asked < 3;
        },
        nullptr, nullptr);
    const Queue::Wait wait{gate, 1};
    const uint64_t waits = pool.submit(pool.begin(), &wait, 1);
    expect(library(true), "held: a submit that waits for a word of ours does not stand in front of the library");
    expect(asked >= 3 && device.graphics.wait(waits, 1'000'000'000), "held: and is done itself");
    device.graphics.set_word(nullptr, nullptr, nullptr);
    pool.destroy();
    fn.vkDestroySemaphore(device.handle, gate, nullptr);
  }
  fn.vkQueueSubmit = g_real_submit;
  fn.vkDestroyFence(device.handle, fence, nullptr);
}

void test_stop(Device& device) {
  const Functions& fn = device.fn;
  Queue& queue = device.graphics;
  if (!queue.timeline || !fn.vkSignalSemaphore) return;
  VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
  type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
  const VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type};
  VkSemaphore gate = VK_NULL_HANDLE;
  expect(fn.vkCreateSemaphore(device.handle, &info, nullptr, &gate) == VK_SUCCESS, "stop: a semaphore");
  CommandPool pool;
  expect(pool.create(device, queue), "stop: a pool");
  const auto count = [](const char* words) {
    const std::lock_guard<std::mutex> hold(g_said_lock);
    size_t found = 0;
    for (size_t at = g_said.find(words); at != std::string::npos; at = g_said.find(words, at + 1)) ++found;
    return found;
  };
  set_log(hear);
  const auto submit = [&](uint64_t value) {
    const VkCommandBuffer cmd = pool.begin();
    const Queue::Wait wait{gate, value};
    return value ? pool.submit(cmd, &wait, 1) : pool.submit(cmd);
  };
  submit(0);
  const uint64_t stands = submit(7), last = submit(0);
  using Clock = std::chrono::steady_clock;
  const Clock::time_point begin = Clock::now();
  // Two threads wait, as the drawing thread and the card's do, one of them in many short waits.
  std::thread other([&] {
    while (!queue.wait(stands, 5'000'000) && Clock::now() - begin < std::chrono::seconds(8)) {
    }
  });
  expect(!queue.wait(last, 300'000'000), "stop: the wait has an end");
  expect(count("the card stood: ") == 0, "stop: no numbers after 0.3 s");
  expect(!queue.wait(last, 3'700'000'000), "stop: the submit stands");
  expect(count("the card stood: point") == 2, "stop: the log says it at once and after 3 s");
  expect(count(("the card stood: point " + std::to_string(stands)).c_str()) == 2, "stop: and which submit it is");
  expect(count("waits for an image 7 (now 0)") == 2, "stop: and what it waits for");
  expect(count("once more, ") == 0, "stop: nothing is told once more for a submit that waits for something else");
  const VkSemaphoreSignalInfo open{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, nullptr, gate, 7};
  expect(fn.vkSignalSemaphore(device.handle, &open) == VK_SUCCESS, "stop: the gate opens");
  expect(queue.wait(last), "stop: it goes on");
  other.join();
  expect(count("and goes on") == 1, "stop: the log says that too");
  const size_t said = count("the card");
  expect(queue.wait(submit(0)) && count("the card") == said, "stop: and nothing more");
  // What is told once more does not come in the way of what is bound and handed over later (test_sparse comes behind).
  if (device.features.sparse_buffers) {
    // The driver binds memory and nobody hears of it, but its fence comes: the program tells the card at once.
    Allocator allocator;
    VkBufferCreateInfo made{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    made.flags = VK_BUFFER_CREATE_SPARSE_BINDING_BIT | VK_BUFFER_CREATE_SPARSE_RESIDENCY_BIT;
    made.size = VkDeviceSize(4) << 20;
    made.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkMemoryRequirements needs{};
    Allocation memory;
    expect(allocator.create(device) && fn.vkCreateBuffer(device.handle, &made, nullptr, &buffer) == VK_SUCCESS,
           "stop: a buffer without memory");
    fn.vkGetBufferMemoryRequirements(device.handle, buffer, &needs);
    expect(allocator.allocate(needs, MemoryUse::kDevice, true, memory, MemoryPiece{}), "stop: memory for it");
    VkSparseMemoryBind part{};
    part.size = VkDeviceSize(2) << 20;
    part.memory = memory.memory;
    part.memoryOffset = memory.offset;
    g_real_bind = fn.vkQueueBindSparse;
    device.fn.vkQueueBindSparse = bind_refused;
    queue.bind(buffer, part);
    expect(queue.wait(submit(0), 1'000'000'000), "stop: a bind that the driver refuses holds nobody");
    device.fn.vkQueueBindSparse = bind_and_forget;
    queue.bind(buffer, part);
    submit(0);
    device.fn.vkQueueBindSparse = g_real_bind;
    const uint64_t second = submit(0);
    expect(queue.wait(second, 1'000'000'000), "stop: a bind that nobody hears of stands for a moment");
    expect(count("the driver's word for it was lost, and the program told the card, ") == 1, "stop: the log says so");
    // One whose fence comes a little before its semaphore: it is not told as lost, or the word would come below ours.
    if (Queue& other = device.transfer; other.valid()) {
      const size_t lost = count("the driver's word for it was lost");
      for (const int ms : {60, 90, 100, 110, 150, 190, 290}) {
        device.fn.vkQueueBindSparse = bind_not_yet;
        queue.bind(buffer, part);
        const uint64_t late = submit(0);
        device.fn.vkQueueBindSparse = g_real_bind;
        uint64_t before = 0;
        std::thread driver([&] {
          std::this_thread::sleep_for(std::chrono::milliseconds(ms));
          fn.vkQueueSubmit(other.handle, 0, nullptr, g_undone);
          std::this_thread::sleep_for(std::chrono::milliseconds(20));
          fn.vkGetSemaphoreCounterValue(device.handle, g_undone_says, &before);
          const VkSemaphoreSignalInfo word{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, nullptr, g_undone_says, g_undone_value};
          fn.vkSignalSemaphore(device.handle, &word);
        });
        expect(queue.wait(late, 2'000'000'000), "stop: a bind whose word comes behind its fence");
        driver.join();
        expect(before < g_undone_value, "stop: nobody told a value above a word that was still to come");
      }
      expect(count("the driver's word for it was lost") == lost, "stop: and no such word is called lost");
    }
    // One that the driver has not done after 3 s. Where the program may say so, the submits go on without it, and else
    // with it.
    const bool may = device.may_say_bound;
    for (const bool say : {false, true}) {
      if (say && !may) break;
      device.may_say_bound = say;
      device.fn.vkQueueBindSparse = bind_not_yet;
      part.resourceOffset = part.size;
      part.memoryOffset += part.size;
      queue.bind(buffer, part);
      const uint64_t third = submit(0);
      device.fn.vkQueueBindSparse = g_real_bind;
      expect(!queue.wait(third, 1'500'000'000), "stop: a bind that is not done stands longer");
      expect(queue.wait(third, 2'500'000'000) == say, "stop: and goes on after 3 s where the program says that it is done");
      expect(count("the driver never said that the memory is bound, and the program told the card that it is, ") == size_t(say),
             "stop: the log says that");
      const VkSparseBufferMemoryBindInfo late_part{buffer, 1, &part};
      // Where the program said so, the driver's own word comes after it, with a lower value. Vulkan does not allow that, so
      // this says what the driver makes of it. Else the submit still waits, and a bind behind it on the same queue would
      // wait for it: then the word comes first here.
      VkTimelineSemaphoreSubmitInfo says{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
      says.signalSemaphoreValueCount = 1;
      says.pSignalSemaphoreValues = &g_undone_value;
      VkBindSparseInfo late{VK_STRUCTURE_TYPE_BIND_SPARSE_INFO, &says};
      late.bufferBindCount = 1;
      late.pBufferBinds = &late_part;
      late.signalSemaphoreCount = say;
      late.pSignalSemaphores = &g_undone_says;
      uint64_t before = 0, after = 0;
      fn.vkGetSemaphoreCounterValue(device.handle, g_undone_says, &before);
      const VkSemaphoreSignalInfo word{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, nullptr, g_undone_says, g_undone_value};
      if (!say) expect(fn.vkSignalSemaphore(device.handle, &word) == VK_SUCCESS && queue.wait(third), "stop: the word comes");
      const VkResult late_made = fn.vkQueueBindSparse(queue.handle, 1, &late, g_undone);
      const VkResult late_done = fn.vkWaitForFences(device.handle, 1, &g_undone, VK_TRUE, 1'000'000'000);
      fn.vkGetSemaphoreCounterValue(device.handle, g_undone_says, &after);
      std::printf("   a bind that says %llu when the semaphore is at %llu: %s, its fence %s, the semaphore then %llu\n",
                  (unsigned long long)g_undone_value, (unsigned long long)before, result_name(late_made),
                  result_name(late_done), (unsigned long long)after);
      expect(late_made == VK_SUCCESS && late_done == VK_SUCCESS && !device.lost(), "stop: the driver does it at last");
      expect(queue.wait(third, 1'000'000'000), "stop: and the submit is done then");
      const uint64_t highest = std::max(before, after);
      part.resourceOffset = 0;
      part.memoryOffset -= part.size;
      queue.bind(buffer, part);
      expect(queue.wait(submit(0), 1'000'000'000), "stop: the next bind is heard of");
      fn.vkGetSemaphoreCounterValue(device.handle, g_undone_says, &after);
      expect(after == highest + 1, "stop: and its value is the next one");
      queue.wait_idle();
    }
    device.may_say_bound = may;
    queue.wait_idle();
    fn.vkDestroyBuffer(device.handle, buffer, nullptr);
    allocator.free(memory);
    allocator.destroy();
  }
  set_log(nullptr);
  pool.destroy();
  fn.vkDestroySemaphore(device.handle, gate, nullptr);
}

// The end of a stop for good. The submits still out come to their end, and memory that is given back meanwhile holds nobody:
// a thread that stands in vkFreeMemory when the program ends keeps the whole program there, and its files (seen with
// NVIDIA's driver 621.47, until the PC starts again). So the gate is opened in every case at the end.
// `ends`: the same when the program ends before that, and with memory that is never bound.
void test_let_go(Instance& instance, const DeviceConfig& config, bool ends) {
  Device device;
  std::string error;
  if (!device.create(instance, config, &error) || !device.graphics.timeline || !device.fn.vkSignalSemaphore) return;
  const Functions& fn = device.fn;
  Queue& queue = device.graphics;
  VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
  type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
  const VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type};
  VkSemaphore gate = VK_NULL_HANDLE;
  Allocator allocator;
  CommandPool pool;
  Buffer used;
  VkDeviceMemory unused = VK_NULL_HANDLE;
  expect(fn.vkCreateSemaphore(device.handle, &info, nullptr, &gate) == VK_SUCCESS && allocator.create(device) &&
             pool.create(device, queue),
         "let go: a gate, an allocator, a pool");
  expect(allocator.make_buffer(VkDeviceSize(64) << 20, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::kDevice, used),
         "let go: a buffer");
  VkMemoryAllocateInfo more{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  more.allocationSize = VkDeviceSize(64) << 20;
  expect(fn.vkAllocateMemory(device.handle, &more, nullptr, &unused) == VK_SUCCESS, "let go: memory that nobody uses");
  uint64_t last = 0;
  VkBuffer sparse = VK_NULL_HANDLE;
  Allocation memory;
  using Clock = std::chrono::steady_clock;
  Clock::time_point begin = Clock::now();
  if (ends) {
    expect(pool.submit(pool.begin()) > 0, "the program's end: a submit");
    device.end_of_program();
    std::printf("   the end of a program whose card is well takes %.1f ms\n",
                std::chrono::duration<double, std::milli>(Clock::now() - begin).count());
    expect(!device.stuck() && !device.lost(), "the program's end: nothing is said of a card that is well");
    // A slow one, that needs longer than half a second for its last frames and goes on with them.
    for (uint64_t value : {1, 2}) {
      const Queue::Wait wait{gate, value};
      pool.submit(pool.begin(), &wait, 1);
    }
    begin = Clock::now();
    std::thread slow([&] {
      for (uint64_t value : {1, 2}) {
        std::this_thread::sleep_for(std::chrono::milliseconds(350));
        const VkSemaphoreSignalInfo open{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, nullptr, gate, value};
        fn.vkSignalSemaphore(device.handle, &open);
      }
    });
    device.end_of_program();
    std::printf("   and of one whose card needs 350 ms for a frame %.0f ms\n",
                std::chrono::duration<double, std::milli>(Clock::now() - begin).count());
    slow.join();
    expect(!device.stuck() && !device.lost(), "the program's end: a slow card is no fault");
    if (device.features.sparse_buffers) {
      VkBufferCreateInfo made{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
      made.flags = VK_BUFFER_CREATE_SPARSE_BINDING_BIT | VK_BUFFER_CREATE_SPARSE_RESIDENCY_BIT;
      made.size = VkDeviceSize(2) << 20;
      made.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
      VkMemoryRequirements needs{};
      expect(fn.vkCreateBuffer(device.handle, &made, nullptr, &sparse) == VK_SUCCESS, "the program's end: a buffer");
      fn.vkGetBufferMemoryRequirements(device.handle, sparse, &needs);
      expect(allocator.allocate(needs, MemoryUse::kDevice, true, memory, MemoryPiece{}), "the program's end: its memory");
      VkSparseMemoryBind part{};
      part.size = made.size;
      part.memory = memory.memory;
      part.memoryOffset = memory.offset;
      const PFN_vkQueueBindSparse real = device.fn.vkQueueBindSparse;
      device.fn.vkQueueBindSparse = bind_not_yet;
      queue.bind(sparse, part);
      last = pool.submit(pool.begin());
      device.fn.vkQueueBindSparse = real;
    }
  }
  for (uint64_t value : {3, 4}) {
    const VkCommandBuffer cmd = pool.begin();
    fn.vkCmdFillBuffer(cmd, used.handle, 0, VK_WHOLE_SIZE, 7);
    const Queue::Wait wait{gate, value};
    last = pool.submit(cmd, &wait, 1);
  }
  begin = Clock::now();
  std::atomic<bool> back{false};
  std::thread frees([&] {
    fn.vkFreeMemory(device.handle, unused, nullptr);
    wait_for_freed_memory(device.handle);
    back = true;
  });
  while (!back && Clock::now() - begin < std::chrono::seconds(1)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  std::printf("   memory that no submit uses, given back while two submits stand: %s after %.0f ms\n",
              back ? "done" : "not done", std::chrono::duration<double, std::milli>(Clock::now() - begin).count());
  expect(!queue.passed(last), "let go: the submits stand");
  // `passed` says yes for a lost device, so the card is asked itself.
  const auto done = [&] {
    uint64_t value = 0;
    return fn.vkGetSemaphoreCounterValue(device.handle, queue.after(last).semaphore, &value) == VK_SUCCESS && value >= last;
  };
  // But not while the card goes on with what it was let go for: whoever hears yes writes over what that reads.
  bool early = false;
  std::thread asks([&] {
    while (!queue.passed(last)) std::this_thread::yield();
    early = !done();
  });
  begin = Clock::now();
  if (ends) device.end_of_program();
  else device.mark_stuck();
  asks.join();
  expect(!early, "let go: nobody hears that a submit is done while the card works on it");
  while ((!done() || !back) && Clock::now() - begin < std::chrono::seconds(2))
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  expect(done(), "let go: the submits come to their end");
  expect(back, "let go: and the memory is given back");
  expect(device.stuck() && device.lost(), "let go: the device counts as lost all the same");
  std::printf("   the end of %s: the last submit is done after %.0f ms\n",
              ends ? "a program whose card stands" : "a stop for good", std::chrono::duration<double, std::milli>(Clock::now() - begin).count());
  // The gate opens itself in every case, or this process could not end.
  VkSemaphoreSignalInfo open{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, nullptr, gate, kFarAhead * 2};
  fn.vkSignalSemaphore(device.handle, &open);
  if (sparse) {
    open.semaphore = g_undone_says;
    fn.vkSignalSemaphore(device.handle, &open);
  }
  frees.join();
  // The driver's own word before anything goes: a slow card (the software card) may still be at work.
  expect(fn.vkDeviceWaitIdle(device.handle) == VK_SUCCESS, "let go: the driver says that all is done");
  if (sparse) {
    fn.vkDestroyBuffer(device.handle, sparse, nullptr);
    allocator.free(memory);
  }
  allocator.destroy(used);
  pool.destroy();
  allocator.destroy();
  fn.vkDestroySemaphore(device.handle, gate, nullptr);
}

void test_sparse(Device& device, const char* way) {
  if (!device.features.sparse_buffers) {
    std::printf("   no sparse buffers on this device (skipped)\n");
    return;
  }
  const Functions& fn = device.fn;
  Queue& queue = device.graphics;
  constexpr VkDeviceSize kPage = VkDeviceSize(2) << 20;
  constexpr uint32_t kPages = 16, kRounds = 120;
  Allocator allocator;
  CommandPool pool;
  expect(allocator.create(device) && pool.create(device, queue), "sparse: allocator and pool");
  VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  info.flags = VK_BUFFER_CREATE_SPARSE_BINDING_BIT | VK_BUFFER_CREATE_SPARSE_RESIDENCY_BIT;
  info.size = kPage * kPages;
  info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  VkBuffer sparse = VK_NULL_HANDLE;
  Buffer back;
  expect(fn.vkCreateBuffer(device.handle, &info, nullptr, &sparse) == VK_SUCCESS, "sparse: the buffer");
  expect(allocator.make_buffer(VkDeviceSize(4) * kPages * kRounds, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                               MemoryUse::kReadback, back),
         "sparse: the readback buffer");
  if (!sparse || !back.data()) return;
  VkMemoryRequirements needs{};
  fn.vkGetBufferMemoryRequirements(device.handle, sparse, &needs);
  expect(needs.alignment && kPage % needs.alignment == 0, "sparse: a page of 2 MB can be bound");
  needs.size = kPage;

  std::mt19937 rng(43);
  std::vector<Allocation> held;            // every page's memory of every round; a page's old one stays alive
  std::vector<bool> bound(kPages, false);
  std::vector<uint32_t> holds(kPages, 0), want;
  uint64_t point = 0;
  std::vector<double> took;  // ms, a submit with binds, while the card has some ms of work before it
  Buffer work;
  expect(allocator.make_buffer(VkDeviceSize(64) << 20, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::kDevice, work), "sparse: work");
  for (uint32_t round = 0; round < kRounds; ++round) {
    if (const VkCommandBuffer busy = work.handle ? pool.begin() : VK_NULL_HANDLE) {
      for (uint32_t i = 0; i < 24; ++i) {
        barrier_buffer(device, busy, work.handle, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, kTransfer, kTransfer);
        fn.vkCmdFillBuffer(busy, work.handle, 0, VK_WHOLE_SIZE, i);
      }
      pool.submit(busy);
    }
    // One to three pages get memory, some of them other memory than before, some none any more.
    const uint32_t changes = 1 + rng() % 3;
    std::vector<uint32_t> fresh, touched;
    for (uint32_t i = 0; i < changes; ++i) {
      const uint32_t page = rng() % kPages;
      if (std::find(touched.begin(), touched.end(), page) != touched.end()) continue;  // once in front of a submit
      touched.push_back(page);
      // The first memory of a part may come while the card works; a change of it only when nobody uses the part.
      if (bound[page]) queue.wait(point);
      VkSparseMemoryBind part{};
      part.resourceOffset = kPage * page;
      part.size = kPage;
      if (bound[page] && rng() % 4 == 0) {
        bound[page] = false;
        holds[page] = 0;
      } else {
        Allocation memory;
        if (!allocator.allocate(needs, MemoryUse::kDevice, true, memory)) continue;
        held.push_back(memory);
        part.memory = memory.memory;
        part.memoryOffset = memory.offset;
        bound[page] = true;
        fresh.push_back(page);
      }
      queue.bind(sparse, part);
    }
    const VkCommandBuffer cb = pool.begin();
    barrier_buffer(device, cb, sparse, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
                   VK_ACCESS_TRANSFER_WRITE_BIT, kTransfer, kTransfer);
    for (uint32_t page : fresh) {
      holds[page] = 0x10000u * (round + 1) + page;
      fn.vkCmdFillBuffer(cb, sparse, kPage * page, kPage, holds[page]);
    }
    // A write into a part without memory goes nowhere.
    for (uint32_t page = 0; page < kPages; ++page)
      if (!bound[page]) fn.vkCmdFillBuffer(cb, sparse, kPage * page, 256, 0xEEEEEEEEu);
    barrier_buffer(device, cb, sparse, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, kTransfer, kTransfer);
    for (uint32_t page = 0; page < kPages; ++page) {
      const VkDeviceSize in_page = 4 * (rng() % (kPage / 4));
      const VkBufferCopy copy{kPage * page + in_page, 4 * VkDeviceSize(round * kPages + page), 4};
      fn.vkCmdCopyBuffer(cb, sparse, back.handle, 1, &copy);
      want.push_back(holds[page]);
    }
    barrier_buffer(device, cb, back.handle, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, kTransfer, kHost);
    const auto begin = std::chrono::steady_clock::now();
    const uint64_t next = pool.submit(cb);
    took.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count());
    expect(next > point, "sparse: a submit behind its binds");
    point = next;
  }
  expect(queue.wait(point), "sparse: the last submit ends");
  allocator.invalidate(back.memory);
  const uint32_t* got = reinterpret_cast<const uint32_t*>(back.data());
  size_t wrong = 0;
  for (size_t i = 0; i < want.size(); ++i) {
    if (got[i] == want[i] || ++wrong > 10) continue;
    std::printf("   submit %zu, part %zu: %08x instead of %08x\n", i / kPages, i % kPages, got[i], want[i]);
  }
  expect(want.size() == size_t(kPages) * kRounds && wrong == 0,
         "sparse: each submit saw the memory bound for it, and zeros where there is none");
  std::sort(took.begin(), took.end());
  std::printf("   sparse buffer, %s: %u submits, %zu parts bound, %zu of %zu values wrong; a submit with binds takes %.2f ms, the "
              "slowest %.2f\n",
              way, kRounds, held.size(), wrong, want.size(), took[took.size() / 2], took.back());
  allocator.destroy(work);
  fn.vkDestroyBuffer(device.handle, sparse, nullptr);
  for (Allocation& memory : held) allocator.free(memory);
  allocator.destroy(back);
  pool.destroy();
  expect(allocator.stats().allocations == 0, "sparse: everything freed");
}

// A bind that never comes (binder.h), played on this device's own table of functions.
enum class Bind { kComes, kForgotten, kStands };  // done; forgotten by the driver; one that waits for a gate, and its queue with it
struct PlayedBinds {
  PFN_vkQueueBindSparse given = nullptr;
  std::mutex lock;
  std::vector<std::pair<VkQueue, Bind>> queues;  // in the order in which they were first asked
  std::vector<Bind> plays;                       // of the first, the second
  VkSemaphore gate = VK_NULL_HANDLE;
  uint64_t open = 1;  // the value that a bind that stands waits for
  uint32_t calls = 0;
} g_binds;
VKAPI_ATTR VkResult VKAPI_CALL played_bind(VkQueue queue, uint32_t count, const VkBindSparseInfo* infos, VkFence fence) {
  const std::lock_guard<std::mutex> hold(g_binds.lock);
  ++g_binds.calls;
  size_t at = 0;
  while (at < g_binds.queues.size() && g_binds.queues[at].first != queue) ++at;
  if (at == g_binds.queues.size()) g_binds.queues.push_back({queue, Bind::kComes});
  const Bind play = at < g_binds.plays.size() ? g_binds.plays[at] : Bind::kComes;
  if (play == Bind::kForgotten) return VK_SUCCESS;
  if (play == Bind::kComes) return g_binds.given(queue, count, infos, fence);
  VkBindSparseInfo info = *infos;
  VkTimelineSemaphoreSubmitInfo values = *static_cast<const VkTimelineSemaphoreSubmitInfo*>(info.pNext);
  const uint64_t open = g_binds.open;
  info.pNext = &values;
  values.waitSemaphoreValueCount = info.waitSemaphoreCount = 1;
  values.pWaitSemaphoreValues = &open;
  info.pWaitSemaphores = &g_binds.gate;
  return g_binds.given(queue, 1, &info, fence);
}

void test_binder(Instance& instance, const DeviceConfig& as) {
  DeviceConfig config = as;
  config.bind_wait = true;
  Device device;
  std::string error;
  if (!device.create(instance, config, &error)) return expect(false, "binder: a device");
  if (!device.features.sparse_buffers || !device.binder.on()) {
    std::printf("   no queue for binds alone on this device (skipped)\n");
    return;
  }
  test_sparse(device, "the processor waits");
  Functions& fn = device.fn;
  Queue& queue = device.graphics;
  constexpr VkDeviceSize kPage = VkDeviceSize(2) << 20;
  constexpr uint32_t kPages = 16;
  Allocator allocator;
  CommandPool pool;
  expect(allocator.create(device) && pool.create(device, queue), "binder: allocator and pool");
  VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  info.flags = VK_BUFFER_CREATE_SPARSE_BINDING_BIT | VK_BUFFER_CREATE_SPARSE_RESIDENCY_BIT;
  info.size = kPage * kPages;
  info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  VkBuffer sparse = VK_NULL_HANDLE;
  Buffer back;
  expect(fn.vkCreateBuffer(device.handle, &info, nullptr, &sparse) == VK_SUCCESS &&
             allocator.make_buffer(4 * kPages, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::kReadback, back), "binder: buffers");
  VkMemoryRequirements needs{};
  fn.vkGetBufferMemoryRequirements(device.handle, sparse, &needs);
  needs.size = kPage;
  std::vector<Allocation> memory(kPages);
  for (Allocation& one : memory) expect(allocator.allocate(needs, MemoryUse::kDevice, true, one), "binder: memory");
  g_binds.gate = VK_NULL_HANDLE;
  g_binds.queues.clear();
  g_binds.plays.clear();
  g_binds.calls = 0;
  g_binds.given = std::exchange(fn.vkQueueBindSparse, played_bind);
  VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
  type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
  const VkSemaphoreCreateInfo gate{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type};
  expect(fn.vkCreateSemaphore(device.handle, &gate, nullptr, &g_binds.gate) == VK_SUCCESS, "binder: a gate");
  using Clock = std::chrono::steady_clock;
  const auto ms_since = [](Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); };
  // The page gets its memory and a word in one submit. Returns what the card then reads there, and how long the submit took.
  double took = 0.0;
  const auto write = [&](uint32_t page, uint32_t word) {
    VkSparseMemoryBind part{};
    part.resourceOffset = kPage * page;
    part.size = kPage;
    part.memory = memory[page].memory;
    part.memoryOffset = memory[page].offset;
    queue.bind(sparse, part);
    device.binder.give();
    const VkCommandBuffer cb = pool.begin();
    fn.vkCmdFillBuffer(cb, sparse, kPage * page, kPage, word);
    barrier_buffer(device, cb, sparse, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, kTransfer, kTransfer);
    const VkBufferCopy copy{kPage * page + 512, 0, 4};
    fn.vkCmdCopyBuffer(cb, sparse, back.handle, 1, &copy);
    barrier_buffer(device, cb, back.handle, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, kTransfer, kHost);
    const auto begin = Clock::now();
    const uint64_t point = pool.submit(cb);
    took = ms_since(begin);
    expect(queue.wait(point, 5'000'000'000), "binder: the card never stands");
    allocator.invalidate(back.memory);
    return *reinterpret_cast<const uint32_t*>(back.data());
  };
  std::vector<Binder::Part> lost;
  expect(write(0, 100) == 100 && write(1, 101) == 101 && g_binds.calls == 2 && g_binds.queues.size() == 1, "binder: one bind each");
  // Forgotten once by the first queue: the second one does it, and the next binds too.
  g_binds.plays = {Bind::kForgotten};
  expect(write(2, 102) == 102 && took > 80.0 && took < 600.0, "binder: a bind that never comes is made once more");
  std::printf("   a bind forgotten: %.0f ms until another queue had made it\n", took);
  expect(write(3, 103) == 103 && g_binds.calls == 5, "binder: and that queue goes on");
  expect(!device.binder.lost(lost) && device.binder.stats().again == 1, "binder: nothing is lost");
  // It stands for good, and its queue with it: nothing else does, not even who waits for the whole device.
  g_binds.plays = {Bind::kComes, Bind::kStands};
  const uint32_t before = g_binds.calls;
  expect(write(4, 104) == 104 && g_binds.calls == before + 2, "binder: a bind that stands");
  auto begin = Clock::now();
  device.wait_idle();
  expect(ms_since(begin) < 2000.0, "binder: the device is waited for without it");
  // And memory comes and goes meanwhile, of a buffer that a submit has used. On a thread of its own, since a driver that waits
  // for the bind here does so until the gate opens (below, in every case).
  std::atomic<int> steps{0};
  Allocator other;
  CommandPool others;
  expect(other.create(device) && others.create(device, queue), "binder: a second allocator");
  std::thread frees([&] {
    Buffer used;
    other.make_buffer(VkDeviceSize(64) << 20, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::kDevice, used);
    ++steps;
    const VkCommandBuffer fill = others.begin();
    fn.vkCmdFillBuffer(fill, used.handle, 0, VK_WHOLE_SIZE, 7);
    queue.wait(others.submit(fill), 5'000'000'000);
    ++steps;
    other.destroy(used);
    ++steps;
    other.destroy();
    ++steps;
  });
  begin = Clock::now();
  while (steps < 4 && ms_since(begin) < 1000.0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  std::printf("   memory given back while a bind stands: %d of 4 steps after %.0f ms\n", steps.load(), ms_since(begin));
  expect(steps == 4, "binder: memory comes and goes while a bind stands");
  expect(write(5, 105) == 105 && !device.binder.lost(lost), "binder: the first queue again");
  // No queue does it: the submit goes without, and what stands there is nothing. The next ones do not wait long.
  g_binds.plays = {Bind::kForgotten, Bind::kForgotten};
  expect(write(6, 106) == 0 && took > 800.0 && took < 3000.0, "binder: no queue binds, and the submit goes without");
  std::printf("   no queue binds: the submit went after %.0f ms\n", took);
  expect(device.binder.lost(lost) && lost.size() == 1 && lost[0].first == sparse && lost[0].second.resourceOffset == 6 * kPage,
         "binder: and says which part it was");
  const uint32_t asked = g_binds.calls;
  expect(write(7, 107) == 0 && took < 200.0 && g_binds.calls == asked, "binder: no long wait and no bind right after it");
  expect(device.binder.lost(lost) && lost.size() == 1, "binder: that one is told too");
  // It binds again: a try a second later, and what was lost can be written.
  g_binds.plays.clear();
  std::this_thread::sleep_for(std::chrono::milliseconds(1100));
  expect(write(6, 206) == 206 && write(7, 207) == 207 && !device.binder.lost(lost), "binder: the lost parts get their memory");
  // The bind that stood comes after all, with the same memory for the same part.
  const VkSemaphoreSignalInfo open{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, nullptr, g_binds.gate, 1};
  expect(fn.vkSignalSemaphore(device.handle, &open) == VK_SUCCESS, "binder: the gate opens");
  frees.join();
  others.destroy();
  begin = Clock::now();
  bool stands = true;
  while (stands && ms_since(begin) < 5000.0) {
    device.binder.hold(stands).unlock();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  const VkCommandBuffer cb = pool.begin();
  const VkBufferCopy copy{kPage * 4 + 512, 0, 4};
  fn.vkCmdCopyBuffer(cb, sparse, back.handle, 1, &copy);
  barrier_buffer(device, cb, back.handle, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, kTransfer, kHost);
  expect(queue.wait(pool.submit(cb)), "binder: a submit after it");
  allocator.invalidate(back.memory);
  expect(*reinterpret_cast<const uint32_t*>(back.data()) == 104, "binder: what was written before it is still there");
  const Binder::Stats stats = device.binder.stats();
  std::printf("   the binder: %llu binds, %llu made once more, %llu parts lost\n", (unsigned long long)stats.binds,
              (unsigned long long)stats.again, (unsigned long long)stats.lost);
  expect(!stands, "binder: then nothing stands any more");
  // The whole card stands for 1.3 s, as when other games fill it: the queue that draws has work that is not done, so there is
  // more patience than for a bind alone, and nothing gets lost.
  g_binds.open = 2;
  g_binds.plays = {Bind::kStands, Bind::kStands};
  const Queue::Wait behind{g_binds.gate, 2, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT};
  pool.submit(pool.begin(), &behind, 1);
  std::thread later([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(1300));
    const VkSemaphoreSignalInfo on{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, nullptr, g_binds.gate, 2};
    fn.vkSignalSemaphore(device.handle, &on);
  });
  expect(write(8, 108) == 108 && took > 1100.0 && took < 2900.0 && !device.binder.lost(lost), "binder: a card that stands is waited for");
  std::printf("   the whole card stands: the submit went after %.0f ms, with its memory\n", took);
  later.join();
  g_binds.open = 1;
  fn.vkQueueBindSparse = g_binds.given;
  device.wait_idle();
  if (!stands) fn.vkDestroySemaphore(device.handle, g_binds.gate, nullptr);
  fn.vkDestroyBuffer(device.handle, sparse, nullptr);
  for (Allocation& one : memory) allocator.free(one);
  allocator.destroy(back);
  pool.destroy();
}

// The program ends, or makes a new device, while a bind stands on every queue that could make it: nobody waits for it, and
// nothing of the old device goes back. The gate opens at the end all the same, so that a fault here cannot leave a program that
// nobody can end. (Seen once with the gate left closed: Windows ended the program by itself after some 15 s, NVIDIA 621.47.)
// The new device is not destroyed: the driver would work for ever at that, with the old one's bind still open.
void test_binder_end(Instance& instance, const DeviceConfig& as) {
  DeviceConfig config = as;
  config.bind_wait = true;
  std::string error;
  VkDevice left = VK_NULL_HANDLE;
  PFN_vkSignalSemaphore signal = nullptr;
  for (const bool stands : {true, false}) {
    Device& device = *new Device;
    if (!device.create(instance, config, &error)) return expect(false, "binder, the end: a device");
    if (!device.binder.on()) return;
    Allocator allocator;
    CommandPool pool;
    expect(allocator.create(device) && pool.create(device, device.graphics), "binder, the end: allocator and pool");
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.flags = VK_BUFFER_CREATE_SPARSE_BINDING_BIT | VK_BUFFER_CREATE_SPARSE_RESIDENCY_BIT;
    info.size = VkDeviceSize(2) << 20;
    info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    Buffer sparse;
    expect(device.fn.vkCreateBuffer(device.handle, &info, nullptr, &sparse.handle) == VK_SUCCESS, "binder, the end: a buffer");
    VkMemoryRequirements needs{};
    device.fn.vkGetBufferMemoryRequirements(device.handle, sparse.handle, &needs);
    Allocation memory;
    expect(allocator.allocate(needs, MemoryUse::kDevice, true, memory), "binder, the end: memory");
    if (stands) {
      VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
      type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
      const VkSemaphoreCreateInfo gate{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type};
      expect(device.fn.vkCreateSemaphore(device.handle, &gate, nullptr, &g_binds.gate) == VK_SUCCESS, "binder, the end: a gate");
      g_binds.queues.clear();
      g_binds.plays = {Bind::kStands, Bind::kStands};
      g_binds.given = std::exchange(device.fn.vkQueueBindSparse, played_bind);
    }
    VkSparseMemoryBind part{};
    part.size = info.size;
    part.memory = memory.memory;
    part.memoryOffset = memory.offset;
    device.graphics.bind(sparse.handle, part);
    const VkCommandBuffer cb = pool.begin();
    device.fn.vkCmdFillBuffer(cb, sparse.handle, 0, VK_WHOLE_SIZE, 1);
    expect(device.graphics.wait(pool.submit(cb), 5'000'000'000), "binder, the end: the card goes on");
    std::vector<Binder::Part> lost;
    expect(device.binder.lost(lost) == stands, "binder, the end: with its memory or without");
    if (!stands) break;
    left = device.handle;
    signal = device.fn.vkSignalSemaphore;
    const auto begin = std::chrono::steady_clock::now();
    device.wait_idle();
    pool.destroy();
    device.binder.leave();
    allocator.destroy(sparse);
    allocator.free(memory);
    allocator.destroy();
    device.destroy();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
    std::printf("   a device ends while a bind stands on every queue: %.0f ms\n", ms);
    expect(ms < 5000.0, "binder, the end: nobody waits for ever");
  }
  const VkSemaphoreSignalInfo open{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, nullptr, g_binds.gate, 1};
  if (left) expect(signal(left, &open) == VK_SUCCESS, "binder, the end: the gate opens");
}

// ---------------------------------------------------------------------------------------------------------------
// A hidden window of the platform. Never shown.

struct TestWindow {
  Window handle;
  bool made = false;
#if defined(_WIN32)
  HWND hwnd = nullptr;
#elif defined(BF_VK_XCB)
  xcb_connection_t* connection = nullptr;
  xcb_window_t window = 0;
#endif

  bool create(uint32_t width, uint32_t height) {
#if defined(_WIN32)
    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = instance;
    wc.lpszClassName = L"bf_backend_test";
    RegisterClassW(&wc);
    RECT r{0, 0, LONG(width), LONG(height)};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    // No WS_VISIBLE and no ShowWindow: the window is never on the screen.
    hwnd = CreateWindowExW(WS_EX_NOACTIVATE, wc.lpszClassName, L"bf backend test", WS_OVERLAPPEDWINDOW, 0, 0,
                           r.right - r.left, r.bottom - r.top, nullptr, nullptr, instance, nullptr);
    if (!hwnd) return false;
    handle.kind = WindowKind::kWin32;
    handle.display = instance;
    handle.window = hwnd;
    made = true;
    return true;
#elif defined(BF_VK_XCB)
    connection = xcb_connect(nullptr, nullptr);
    if (!connection || xcb_connection_has_error(connection)) return false;
    xcb_screen_t* screen = xcb_setup_roots_iterator(xcb_get_setup(connection)).data;
    window = xcb_generate_id(connection);
    // Never mapped: the window is never on the screen.
    xcb_create_window(connection, XCB_COPY_FROM_PARENT, window, screen->root, 0, 0, uint16_t(width), uint16_t(height),
                      0, XCB_WINDOW_CLASS_INPUT_OUTPUT, screen->root_visual, 0, nullptr);
    xcb_flush(connection);
    handle.kind = WindowKind::kXcb;
    handle.display = connection;
    handle.xcb_window = window;
    made = true;
    return true;
#else
    (void)width, (void)height;
    return false;
#endif
  }

  void resize(uint32_t width, uint32_t height) {
#if defined(_WIN32)
    RECT r{0, 0, LONG(width), LONG(height)};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    SetWindowPos(hwnd, nullptr, 0, 0, r.right - r.left, r.bottom - r.top,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
#elif defined(BF_VK_XCB)
    const uint32_t values[2] = {width, height};
    xcb_configure_window(connection, window, XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT, values);
    xcb_flush(connection);
    // A window manager gets the wish first and does it when it likes, so the server is asked until the size is there.
    for (int i = 0; i < 400; ++i) {
      xcb_get_geometry_reply_t* const now = xcb_get_geometry_reply(connection, xcb_get_geometry(connection, window), nullptr);
      const bool there = now && now->width == width && now->height == height;
      std::free(now);
      if (there) break;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
#else
    (void)width, (void)height;
#endif
  }

  void destroy() {
    if (!made) return;
#if defined(_WIN32)
    DestroyWindow(hwnd);
#elif defined(BF_VK_XCB)
    xcb_destroy_window(connection, window);
    xcb_disconnect(connection);
#endif
    made = false;
  }
};

// N06 of docs/move-0487.md: the fallback sampler of a combined image sampler with none of its own.
void test_fallback_sampler(Device& device) {
  const VkSampler first = device.fallback_sampler("backend test");
  expect(first != VK_NULL_HANDLE, "fallback sampler: made");
  expect(device.fallback_sampler("backend test") == first, "fallback sampler: made once, the same each time");
}

// A driver that waits for its own lock in the calls that end a pipeline, a layout or a cache, as NVIDIA's does while it
// writes its file.
struct LockedDriver {
  std::mutex lock;
  std::vector<uintptr_t> given;
  std::vector<std::thread::id> by;
  void take(uintptr_t handle) {
    std::lock_guard<std::mutex> hold(lock);
    given.push_back(handle);
    by.push_back(std::this_thread::get_id());
  }
};
LockedDriver g_driver;
constexpr uintptr_t kLayouts = 1000, kCaches = 2000;  // where their numbers begin, behind the pipelines'
void VKAPI_CALL locked_pipeline(VkDevice, VkPipeline pipeline, const VkAllocationCallbacks*) {
  g_driver.take(uintptr_t(pipeline));
}
void VKAPI_CALL locked_layout(VkDevice, VkPipelineLayout layout, const VkAllocationCallbacks*) {
  g_driver.take(kLayouts + uintptr_t(layout));
}
void VKAPI_CALL locked_cache(VkDevice, VkPipelineCache cache, const VkAllocationCallbacks*) {
  g_driver.take(kCaches + uintptr_t(cache));
}

// The thread that gives a pipeline, its layout or a cache back never waits for that lock, and each one goes back once.
#if defined(_WIN32)
// platform/core/own_threads.h, which the end of a device asks.
void test_own_threads() {
  const auto count = [](DWORD wanted) {
    int found = 0;
    bf::each_own_thread(THREAD_QUERY_LIMITED_INFORMATION, [&](HANDLE thread, DWORD id) {
      found += id == wanted && GetThreadId(thread) == id;
      CloseHandle(thread);
    });
    return found;
  };
  expect(count(GetCurrentThreadId()) == 1, "the calling thread is one of the program's");
  const HANDLE go = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  DWORD id = 0;
  const HANDLE other =
      CreateThread(nullptr, 0, [](void* event) -> DWORD { return WaitForSingleObject(event, INFINITE); }, go, 0, &id);
  expect(count(id) == 1, "so is one that it began");
  SetEvent(go);
  WaitForSingleObject(other, INFINITE);
  expect(count(id) == 0, "and not when it has ended, though a handle of it is open");
  CloseHandle(other);
  CloseHandle(go);
}
#endif

void test_later() {
  constexpr uintptr_t kEach = 200;
  const VkDevice device = reinterpret_cast<VkDevice>(uintptr_t(0x1000));
  Functions fn;
  fn.vkDestroyPipeline = locked_pipeline;
  fn.vkDestroyPipelineLayout = locked_layout;
  fn.vkDestroyPipelineCache = locked_cache;
  destroy_pipelines_later(device, fn);
  std::atomic<bool> writes{false}, gave{false}, writer_done{false};
  std::thread writer([&] {
    std::lock_guard<std::mutex> hold(g_driver.lock);
    writes = true;
    for (int i = 0; i < 5000 && !gave; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    writer_done = true;
  });
  while (!writes) std::this_thread::yield();
  for (uintptr_t i = 1; i <= kEach; ++i) {
    fn.vkDestroyPipeline(device, reinterpret_cast<VkPipeline>(i), nullptr);
    fn.vkDestroyPipeline(device, VK_NULL_HANDLE, nullptr);
    fn.vkDestroyPipelineLayout(device, reinterpret_cast<VkPipelineLayout>(i), nullptr);
    fn.vkDestroyPipelineLayout(device, VK_NULL_HANDLE, nullptr);
    fn.vkDestroyPipelineCache(device, reinterpret_cast<VkPipelineCache>(i), nullptr);
    fn.vkDestroyPipelineCache(device, VK_NULL_HANDLE, nullptr);
  }
  expect(!writer_done, "pipelines later: given back while the driver writes, without a wait");
  gave = true;
  writer.join();
  end_destroying(device);
  std::vector<uintptr_t> all;
  for (const uintptr_t first : {uintptr_t(0), kLayouts, kCaches})
    for (uintptr_t i = 1; i <= kEach; ++i) all.push_back(first + i);
  std::sort(g_driver.given.begin(), g_driver.given.end());
  expect(g_driver.given == all, "pipelines later: the driver gets each pipeline, layout and cache, once");
  expect(std::find(g_driver.by.begin(), g_driver.by.end(), std::this_thread::get_id()) == g_driver.by.end(),
         "pipelines later: none of them from the thread that gave it");
  end_destroying(device);  // twice does no harm
}

LockedDriver g_moves;  // the lock of the card's memory, which is another one
void VKAPI_CALL locked_free(VkDevice, VkDeviceMemory memory, const VkAllocationCallbacks*) {
  g_moves.take(uintptr_t(memory));
}

// The thread that frees memory never waits for the driver, and whoever needs that memory can wait for it, also while the
// driver writes its file and the end of a pipeline stands.
void test_memory_later() {
  constexpr uintptr_t kEach = 200;
  const VkDevice device = reinterpret_cast<VkDevice>(uintptr_t(0x2000));
  g_driver.given.clear();
  Functions fn;
  fn.vkDestroyPipeline = locked_pipeline;
  fn.vkFreeMemory = locked_free;
  destroy_pipelines_later(device, fn);
  free_memory_later(device, fn);
  expect(!wait_for_freed_memory(device), "memory later: none was freed, so there is none to wait for");
  std::unique_lock<std::mutex> writes(g_driver.lock);
  fn.vkDestroyPipeline(device, reinterpret_cast<VkPipeline>(uintptr_t(1)), nullptr);
  bool heard = false, back = true;
  uintptr_t given = 0;
  for (int round = 0; round < 5; ++round) {
    std::unique_lock<std::mutex> stands(g_moves.lock);
    for (uintptr_t i = 1; i <= kEach; ++i) fn.vkFreeMemory(device, reinterpret_cast<VkDeviceMemory>(given + i), nullptr);
    fn.vkFreeMemory(device, VK_NULL_HANDLE, nullptr);
    expect(g_moves.given.size() == given, "memory later: freed while the driver stands, without a wait");
    given += kEach;
    std::thread driver([&] {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      stands.unlock();
    });
    heard = wait_for_freed_memory(device) || heard;  // on a full PC a round may be through before it is asked
    std::lock_guard<std::mutex> look(g_moves.lock);
    back = back && g_moves.given.size() == given;
    driver.join();
  }
  expect(heard, "memory later: it says that some was on its way");
  expect(back, "memory later: behind the wait all of it is back");
  expect(g_driver.given.empty(), "memory later: the end of a pipeline stood all that time");
  writes.unlock();
  end_destroying(device);
  bool in_order = g_moves.given.size() == given;
  for (uintptr_t i = 0; in_order && i < given; ++i) in_order = g_moves.given[i] == i + 1;
  expect(in_order, "memory later: the driver gets each piece once, in the order it was freed");
  expect(std::find(g_moves.by.begin(), g_moves.by.end(), std::this_thread::get_id()) == g_moves.by.end(),
         "memory later: none of them from the thread that freed it");
}

// A card with room for 128 MB whose driver takes its time to get memory back.
struct FullCard {
  Functions driver;
  const VkPhysicalDeviceMemoryProperties* types = nullptr;
  std::mutex lock;
  std::vector<std::pair<VkDeviceMemory, VkDeviceSize>> held;
  VkDeviceSize bytes = 0;
};
FullCard g_full;
VkResult VKAPI_CALL full_allocate(VkDevice device, const VkMemoryAllocateInfo* info, const VkAllocationCallbacks* callbacks,
                                  VkDeviceMemory* out) {
  const bool counts =
      g_full.types->memoryTypes[info->memoryTypeIndex].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
  std::lock_guard<std::mutex> hold(g_full.lock);
  if (counts && g_full.bytes + info->allocationSize > VkDeviceSize(128) << 20) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
  const VkResult made = g_full.driver.vkAllocateMemory(device, info, callbacks, out);
  if (made == VK_SUCCESS && counts) g_full.held.push_back({*out, info->allocationSize}), g_full.bytes += info->allocationSize;
  return made;
}
void VKAPI_CALL full_free(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks* callbacks) {
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  g_full.driver.vkFreeMemory(device, memory, callbacks);
  std::lock_guard<std::mutex> hold(g_full.lock);
  for (size_t i = 0; i < g_full.held.size(); ++i)
    if (g_full.held[i].first == memory) {
      g_full.bytes -= g_full.held[i].second;
      g_full.held.erase(g_full.held.begin() + std::ptrdiff_t(i));
      break;
    }
}

// What was freed just before is there for the next one, though it is another thread that gives it back.
void test_full_card(Instance& instance, int32_t index) {
  std::printf("-- a full card\n");
  Device device;
  DeviceConfig dc;
  dc.index = index;
  dc.memory_later = false;  // its own goes on top of the card with little room
  std::string error;
  if (!device.create(instance, dc, &error)) return expect(false, "full card: a device");
  g_full.driver = device.fn;
  g_full.types = &device.memory;
  device.fn.vkAllocateMemory = full_allocate;
  device.fn.vkFreeMemory = full_free;
  free_memory_later(device.handle, device.fn);
  {
    Allocator allocator;
    expect(allocator.create(device), "full card: an allocator");
    const auto make = [&](Buffer& out) {
      return allocator.make_buffer(VkDeviceSize(60) << 20, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::kDevice, out);
    };
    // A software card has one kind of memory, so there the third gets none.
    bool other = false;
    for (uint32_t i = 0; i < device.memory.memoryTypeCount; ++i)
      other |= !(device.memory.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    const auto full = [&](Buffer& out) { return make(out) ? out.memory.off_card : !other; };
    Buffer a, b, c;
    expect(make(a) && make(b) && !a.memory.off_card && !b.memory.off_card, "full card: two of them fill it");
    expect(full(c), other ? "full card: a third gets the PC's memory" : "full card: a third gets none");
    for (int i = 0; i < 4; ++i) {
      allocator.destroy(c);
      allocator.destroy(a);
      const auto from = std::chrono::steady_clock::now();
      const bool made = make(c) && !c.memory.off_card;
      expect(made, "full card: the room of one that was freed just before is there for the next");
      expect(std::chrono::steady_clock::now() - from > std::chrono::milliseconds(20),
             "full card: it waited until the driver had it back");
      std::swap(a, c);
      expect(full(c), "full card: and it is full again");
    }
    allocator.destroy(a), allocator.destroy(b), allocator.destroy(c);
    allocator.destroy();
  }
  device.destroy();
  expect(g_full.held.empty() && g_full.bytes == 0, "full card: all of it is back before the device goes");
}

// The same with this PC's own driver: a thread with the name of the one that draws ends one of each, and the played
// store (pretend.h, "store") sees no call that would wait. Without the thread of its own it sees each of them. After
// this test every device of the process has the played store.
const Device* g_ends = nullptr;
PFN_vkDeviceWaitIdle g_real_idle = nullptr;
int g_noted = 0;
VkResult VKAPI_CALL idle_with_a_call(VkDevice device) {
  if (g_ends->watch()) {
    const InDriver in(*g_ends, "a call at the end");
    ++g_noted;
  }
  return g_real_idle(device);
}

// The thread that makes the calls ends after the watch's own threads, and it writes down there what it calls.
void test_end_of_watch(Instance& instance, int32_t index) {
  std::printf("-- a call into the driver while the device ends\n");
  Device device;
  DeviceConfig dc;
  dc.index = index;
  std::string error;
  if (!device.create(instance, dc, &error)) return expect(false, "the end of the watch: a device");
  g_ends = &device;
  g_noted = 0;
  g_real_idle = std::exchange(device.fn.vkDeviceWaitIdle, idle_with_a_call);
  device.destroy();
  expect(g_noted == 1, "the watch is there until the last thread has ended");
  expect(!device.watch() && !device.stands(), "and gone with the device");
}

void test_store(int32_t index) {
  // A compute program that does nothing.
  static const uint32_t kNothing[] = {
      0x07230203, 0x00010000, 0, 6, 0, 2u << 16 | 17, 1, 3u << 16 | 14, 0, 1, 5u << 16 | 15, 5, 4, 0x6E69616D, 0,
      6u << 16 | 16, 4, 17, 1, 1, 1, 2u << 16 | 19, 2, 3u << 16 | 33, 3, 2, 5u << 16 | 54, 2, 4, 0, 3, 2u << 16 | 248, 5,
      1u << 16 | 253, 1u << 16 | 56};
  std::printf("-- the driver's store\n");
  Instance instance;
  InstanceConfig ic;
  ic.application = "bf backend test";
  ic.surfaces = false;
  ic.pretend = "store";
  std::string error;
  if (!instance.create(ic, &error)) return expect(false, "store: an instance");
  for (const bool later : {true, false}) {
    Device device;
    DeviceConfig dc;
    dc.index = index;
    dc.pipelines_later = later;
    dc.pool = false;  // it answers for a layout that is there already, and keeps what is given back
    if (!device.create(instance, dc, &error)) return expect(false, "store: a device");
    const Functions& fn = device.fn;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipelineCache cache = VK_NULL_HANDLE;
    bool made = false;
    const uint64_t at_first = pretend_waits();
    std::thread([&] {
      bf::name_this_thread("BF Compile");
      VkShaderModuleCreateInfo words{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
      words.codeSize = sizeof(kNothing), words.pCode = kNothing;
      VkShaderModule module = VK_NULL_HANDLE;
      const VkPipelineLayoutCreateInfo empty{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
      const VkPipelineCacheCreateInfo none{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
      made = fn.vkCreateShaderModule(device.handle, &words, nullptr, &module) == VK_SUCCESS &&
             fn.vkCreatePipelineLayout(device.handle, &empty, nullptr, &layout) == VK_SUCCESS &&
             fn.vkCreatePipelineCache(device.handle, &none, nullptr, &cache) == VK_SUCCESS;
      if (!made) return;
      VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
      info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
      info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT, info.stage.module = module, info.stage.pName = "main";
      info.layout = layout;
      made = fn.vkCreateComputePipelines(device.handle, cache, 1, &info, nullptr, &pipeline) == VK_SUCCESS;
      fn.vkDestroyShaderModule(device.handle, module, nullptr);
    }).join();
    expect(made, "store: a worker makes a pipeline, its layout and a cache");
    expect(pretend_waits() == at_first, "store: a worker may wait");
    uint64_t begun = 0;
    std::thread([&] {
      bf::name_this_thread("BF Draw");
      // To make one waits too, and nothing can put that off: the guard has to see it.
      const VkPipelineLayoutCreateInfo empty{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
      VkPipelineLayout another = VK_NULL_HANDLE;
      fn.vkCreatePipelineLayout(device.handle, &empty, nullptr, &another);
      begun = pretend_waits();
      expect(begun == at_first + 1, "store: a layout made by the thread that draws is seen");
      fn.vkDestroyPipelineLayout(device.handle, another, nullptr);
      fn.vkDestroyPipeline(device.handle, pipeline, nullptr);
      fn.vkDestroyPipelineLayout(device.handle, layout, nullptr);
      fn.vkDestroyPipelineCache(device.handle, cache, nullptr);
    }).join();
    const uint64_t waits = pretend_waits() - begun;
    if (later) expect(waits == 0, "store: the thread that draws ends them without a call that waits");
    else expect(waits == 4, "store: without the thread of its own each of the four would wait");
    device.destroy();
  }
}

// A driver that takes three seconds to say how much of the card's memory is used: whoever draws goes on, and the device's end waits for a second
// at most.
void test_memory_asked(int32_t index) {
  std::printf("-- the question how much of the card's memory is used\n");
  using Clock = std::chrono::steady_clock;
  const auto ms = [](Clock::time_point from) { return std::chrono::duration<double, std::milli>(Clock::now() - from).count(); };
  for (const char* words : {"memory_asked=20", "memory_asked=3000"}) {
    const bool slow = !std::strcmp(words, "memory_asked=3000");
    Instance instance;
    InstanceConfig ic;
    ic.surfaces = false;
    ic.pretend = words;
    Device device;
    DeviceConfig dc;
    dc.index = index;
    std::string error;
    if (!instance.create(ic, &error) || !device.create(instance, dc, &error)) return expect(false, "memory asked: a device");
    CardMemory said;
    expect(!device.known_memory().heap, "memory asked: nothing is known before the first question");
    Clock::time_point begun = Clock::now();
    const uint64_t first = device.ask_memory(), second = device.ask_memory();
    expect(second > first && !device.memory_said(second, said), "memory asked: an answer that is not there yet");
    expect(ms(begun) < 15, "memory asked: who asks does not wait");
    if (!slow) {
      while (!device.memory_said(second, said) && ms(begun) < 2000) std::this_thread::sleep_for(std::chrono::milliseconds(1));
      const CardMemory own = device.card_memory();
      expect(said.heap && said.heap == own.heap && said.budget == own.budget, "memory asked: the answer is the driver's");
    }
    else std::this_thread::sleep_for(std::chrono::milliseconds(100));  // its thread is in the driver by then
    begun = Clock::now();
    device.destroy();
    const double took = ms(begun);
    expect(slow ? took >= 990 && took < 2500 : took < 900, "memory asked: the device's end waits a second at most");
    expect(instance.stays == slow, "memory asked: the instance stays while its thread is in the driver");
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(2500));  // the answer comes to nobody
}

// N01 of docs/move-0487.md: a lost device is reported, and nothing waits for it for ever. The device is unusable
// after this test.
void test_lost(Device& device, const char* label) {
  std::string what = std::string("lost device (") + label + "): ";
  expect(!device.lost(), (what + "not lost at the start").c_str());
  expect(device.note(VK_SUCCESS, "test") == VK_SUCCESS && !device.lost(), (what + "a success is no loss").c_str());
  expect(device.note(VK_ERROR_OUT_OF_DATE_KHR, "test") == VK_ERROR_OUT_OF_DATE_KHR && !device.lost(),
         (what + "another error is no loss").c_str());
  CommandPool pool;
  expect(pool.create(device, device.graphics), (what + "a pool").c_str());
  VkCommandBuffer cb = pool.begin();
  const uint64_t before = pool.submit(cb);
  expect(before != 0, (what + "a submit before the loss").c_str());
  // This card is not lost in truth, so what it works at must not be destroyed below.
  expect(device.graphics.wait(before), (what + "and the card is through with it").c_str());
  expect(device.note(VK_ERROR_DEVICE_LOST, "the test") == VK_ERROR_DEVICE_LOST && device.lost(),
         (what + "VK_ERROR_DEVICE_LOST marks it lost").c_str());
  device.mark_lost("again");  // logged once only
  expect(device.lost(), (what + "stays lost").c_str());
  VkResult result = VK_SUCCESS;
  Queue::Submit none;
  expect(device.graphics.submit(none, &result) == 0 && result == VK_ERROR_DEVICE_LOST,
         (what + "a submit is refused with VK_ERROR_DEVICE_LOST").c_str());
  expect(device.graphics.passed(before) && device.graphics.passed(before + 1000),
         (what + "every point counts as passed, so no poll waits for ever").c_str());
  expect(!device.graphics.wait(before + 1000, 1000000000ull), (what + "a wait returns false at once").c_str());
  expect(device.upload_queue().passed(1u << 30), (what + "the upload queue too").c_str());
  device.fn.vkDeviceWaitIdle(device.handle);  // the card itself is not lost, and may still be at the submit
  pool.destroy();  // waits for its submits: returns at once
}

// Clears each image the swap chain gives and presents it, `count` times.
int present_frames(Device& device, Swapchain& chain, FrameRing& frames, uint32_t count, uint64_t first_id = 0) {
  int presented = 0;
  for (uint32_t i = 0; i < count; ++i) {
    Swapchain::Frame frame;
    const Swapchain::Status got = chain.acquire(frame, 2000000000ull);
    if (got != Swapchain::Status::kOk && got != Swapchain::Status::kSuboptimal) {
      std::printf("   acquire said %d\n", int(got));
      break;
    }
    VkCommandBuffer cb = frames.begin();
    barrier_image(device, cb, frame.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                  VK_ACCESS_TRANSFER_WRITE_BIT, kTransfer, kTransfer);
    VkClearColorValue color{};
    color.float32[0] = 0.1f * float(i % 10);
    color.float32[3] = 1.0f;
    const VkImageSubresourceRange whole{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    device.fn.vkCmdClearColorImage(cb, frame.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &whole);
    barrier_image(device, cb, frame.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                  VK_ACCESS_TRANSFER_WRITE_BIT, 0, kTransfer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    // The acquire semaphore is waited for at the transfer stage, where the image is first written.
    Queue::Wait wait;
    wait.semaphore = frame.acquired;
    wait.stages = kTransfer;
    const uint64_t point = frames.submit(&wait, 1, &frame.ready, 1);
    const Swapchain::Status shown = chain.present(frame, point, first_id ? first_id + i : 0);
    if (shown != Swapchain::Status::kOk && shown != Swapchain::Status::kSuboptimal) {
      std::printf("   present said %d\n", int(shown));
      break;
    }
    ++presented;
  }
  return presented;
}

PFN_vkQueuePresentKHR g_present = nullptr;

// Another program between ours and the driver, as recorders are: it copies each picture on the queue that shows it, when
// it is shown, after what was submitted there before and with no semaphore.
struct Recorder {
  struct Copy {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer commands = VK_NULL_HANDLE;
    VkFence done = VK_NULL_HANDLE;
    Buffer buffer;
    uint32_t wanted = 0;  // the picture's red, 0: nothing copied yet
  };
  Device* device = nullptr;
  Allocator* memory = nullptr;
  const std::vector<VkImage>* images = nullptr;
  Copy copies[4];
  uint32_t next = 0, wanted = 0, seen = 0, unfinished = 0;

  void look(Copy& c) {
    if (!c.wanted) return;
    device->fn.vkWaitForFences(device->handle, 1, &c.done, VK_TRUE, UINT64_MAX);
    memory->invalidate(c.buffer.memory);
    const uint8_t* texel = c.buffer.data();  // red is the first or the third byte, and the other one is nothing
    ++seen;
    unfinished += uint32_t(texel[0]) + texel[2] != c.wanted;
    c.wanted = 0;
  }
  void copy(VkQueue queue, VkImage image) {
    const Functions& fn = device->fn;
    Copy& c = copies[next++ % 4];
    look(c);
    fn.vkResetFences(device->handle, 1, &c.done);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    fn.vkBeginCommandBuffer(c.commands, &begin);
    const VkPipelineStageFlags all = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    barrier_image(*device, c.commands, image, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, all, kTransfer);
    VkBufferImageCopy part{};
    part.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    part.imageExtent = {4, 4, 1};
    fn.vkCmdCopyImageToBuffer(c.commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, c.buffer.handle, 1, &part);
    barrier_image(*device, c.commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                  VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_MEMORY_READ_BIT, kTransfer, all);
    fn.vkEndCommandBuffer(c.commands);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &c.commands;
    if (fn.vkQueueSubmit(queue, 1, &submit, c.done) == VK_SUCCESS) c.wanted = wanted;
  }
};
Recorder* g_recorder = nullptr;
uint32_t g_recorders_errors = 0;  // of the validation layer
VKAPI_ATTR VkResult VKAPI_CALL recorded_present(VkQueue queue, const VkPresentInfoKHR* info) {
  g_recorder->copy(queue, (*g_recorder->images)[info->pImageIndices[0]]);
  return g_present(queue, info);
}

// A recorder gets every picture whole. `hand_over` is off with --no-hand-over: on a card with a second queue of the
// graphics family it then gets pictures that are not drawn yet (400 of 400 on an RTX 4070 Ti).
void test_recorder(Device& device, Surface& surface, bool hand_over) {
  std::string error;
  Allocator memory;
  Swapchain chain;
  SwapchainConfig sc;
  sc.mode = VK_PRESENT_MODE_IMMEDIATE_KHR;
  sc.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  chain.hands_over = hand_over;
  FrameRing frames;
  Buffer work;
  expect(memory.create(device) && chain.create(device, surface, sc, 800, 450, &error) && chain.handle &&
             frames.create(device, device.graphics, 2) &&
             memory.make_buffer(VkDeviceSize(64) << 20, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::kDevice, work),
         "what the recorder's test needs");
  if (!chain.handle || !work.handle) return;
  const Functions& fn = device.fn;
  Recorder recorder;
  recorder.device = &device;
  recorder.memory = &memory;
  recorder.images = &chain.images;
  for (Recorder::Copy& c : recorder.copies) {
    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool.queueFamilyIndex = device.present_queue().family;
    fn.vkCreateCommandPool(device.handle, &pool, nullptr, &c.pool);
    VkCommandBufferAllocateInfo one{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    one.commandPool = c.pool;
    one.commandBufferCount = 1;
    fn.vkAllocateCommandBuffers(device.handle, &one, &c.commands);
    const VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fn.vkCreateFence(device.handle, &fence, nullptr, &c.done);
    memory.make_buffer(4 * 4 * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::kReadback, c.buffer);
  }
  g_recorder = &recorder;
  g_present = device.fn.vkQueuePresentKHR;
  device.fn.vkQueuePresentKHR = recorded_present;
  const uint32_t kPictures = 60;
  for (uint32_t i = 0; i < kPictures; ++i) {
    Swapchain::Frame frame;
    const Swapchain::Status got = chain.acquire(frame, 2000000000ull);
    if (got != Swapchain::Status::kOk && got != Swapchain::Status::kSuboptimal) break;
    VkCommandBuffer cb = frames.begin();
    for (uint32_t n = 0; n < 40; ++n) {  // the card is busy for some milliseconds before it comes to the picture
      fn.vkCmdFillBuffer(cb, work.handle, 0, VK_WHOLE_SIZE, i + n);
      barrier_buffer(device, cb, work.handle, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, kTransfer, kTransfer);
    }
    barrier_image(device, cb, frame.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                  VK_ACCESS_TRANSFER_WRITE_BIT, kTransfer, kTransfer);
    recorder.wanted = 1 + i * 4;
    VkClearColorValue color{};
    color.float32[0] = float(recorder.wanted) / 255.0f;
    const VkImageSubresourceRange whole{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    fn.vkCmdClearColorImage(cb, frame.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &whole);
    barrier_image(device, cb, frame.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                  VK_ACCESS_TRANSFER_WRITE_BIT, 0, kTransfer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    Queue::Wait wait;
    wait.semaphore = frame.acquired;
    wait.stages = kTransfer;
    const uint64_t point = frames.submit(&wait, 1, &frame.ready, 1);
    const Swapchain::Status shown = chain.present(frame, point);
    if (shown != Swapchain::Status::kOk && shown != Swapchain::Status::kSuboptimal) break;
  }
  for (Recorder::Copy& c : recorder.copies) recorder.look(c);
  std::printf("   a recorder on the %s: %u of %u pictures copied, %u of them not drawn yet\n",
              device.presenter.valid() ? "queue of the presents" : "one queue", recorder.seen, kPictures, recorder.unfinished);
  expect(recorder.seen == kPictures && recorder.unfinished == 0, "a recorder gets every picture whole");
  device.wait_idle();
  device.fn.vkQueuePresentKHR = g_present;
  for (Recorder::Copy& c : recorder.copies) {
    fn.vkDestroyFence(device.handle, c.done, nullptr);
    fn.vkDestroyCommandPool(device.handle, c.pool, nullptr);
    memory.destroy(c.buffer);
  }
  memory.destroy(work);
  frames.destroy();
  chain.destroy();
  memory.destroy();
}

// A present that stands in the driver for half a second, as it does on a PC whose graphics card other programs fill.
std::atomic<bool> g_stands{false}, g_slow{false};
VKAPI_ATTR VkResult VKAPI_CALL slow_present(VkQueue queue, const VkPresentInfoKHR* info) {
  if (g_slow.load()) {
    g_stands.store(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
  }
  return g_present(queue, info);
}

// The other threads' submits go on while a present stands. On one queue they would stand too: a queue takes one call
// at a time. `one_queue` (--one-queue) shows that: the check then fails.
void test_standing_present(Device& device, Swapchain& chain, FrameRing& frames, bool one_queue) {
  if (!device.presenter.valid() && !one_queue) {
    std::printf("   the graphics family has one queue: presents and submits share it (skipped)\n");
    return;
  }
  FrameRing others;
  expect(others.create(device, device.graphics, 2), "a frame ring of the other thread");
  g_present = device.fn.vkQueuePresentKHR;
  device.fn.vkQueuePresentKHR = slow_present;
  g_slow.store(true);
  std::thread shows([&] { expect(present_frames(device, chain, frames, 1) == 1, "the slow present"); });
  while (!g_stands.load()) std::this_thread::yield();
  const auto begun = std::chrono::steady_clock::now();
  for (int i = 0; i < 3; ++i) {
    others.begin();
    expect(others.submit() != 0, "a submit while a present stands");
  }
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count();
  std::printf("   three submits while a present stood for 500 ms: %.1f ms\n", ms);
  expect(ms < 300.0, "submits do not wait for a present that stands");
  shows.join();
  g_slow.store(false);
  device.fn.vkQueuePresentKHR = g_present;
  others.destroy();
}

#if defined(_WIN32)
// A window manager that another program holds up: GetPropW, for the program and for dwmapi.dll, answers only when
// g_held_until has passed. The driver's present calls it through dwmapi.dll.
using GetProp = HANDLE(WINAPI*)(HWND, LPCWSTR);
GetProp g_get_prop = nullptr;
std::atomic<int64_t> g_held_until{0};
std::atomic<int> g_held{0};
int64_t now_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
HANDLE WINAPI held_get_prop(HWND window, LPCWSTR name) {
  if (now_ms() < g_held_until.load()) ++g_held;
  while (now_ms() < g_held_until.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  return g_get_prop(window, name);
}

// Puts `to` in every place of a module's data that holds `from`: its table of imports.
int redirect(HMODULE module, void* from, void* to) {
  if (!module) return 0;
  uint8_t* base = reinterpret_cast<uint8_t*>(module);
  const auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
  const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
  int done = 0;
  for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
    if (section->Characteristics & IMAGE_SCN_MEM_EXECUTE) continue;
    for (size_t at = 0; at + sizeof(void*) <= section->Misc.VirtualSize; at += sizeof(void*)) {
      void** place = reinterpret_cast<void**>(base + section->VirtualAddress + at);
      if (*place != from || place == reinterpret_cast<void**>(&g_get_prop)) continue;
      DWORD before = 0;
      if (!VirtualProtect(place, sizeof(void*), PAGE_READWRITE, &before)) continue;
      *place = to;
      VirtualProtect(place, sizeof(void*), before, &before);
      ++done;
    }
  }
  return done;
}

// The other threads' submits go on while the window manager stands. `ask` is off with --no-ask: with NVIDIA's driver the
// check then fails, since its present waits for the window manager with the lock held that a submit needs.
void test_standing_window(Device& device, Surface& surface, Swapchain& chain, FrameRing& frames, bool ask) {
  g_get_prop = reinterpret_cast<GetProp>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("user32.dll"), "GetPropW")));
  void* const real = reinterpret_cast<void*>(g_get_prop);
  void* const ours = reinterpret_cast<void*>(&held_get_prop);
  if (!g_get_prop || !redirect(GetModuleHandleA("dwmapi.dll"), real, ours)) {
    std::printf("   no dwmapi.dll that asks for a window's property (skipped)\n");
    return;
  }
  redirect(GetModuleHandleA(nullptr), real, ours);
  surface.asks_window = ask;
  FrameRing others;
  expect(others.create(device, device.graphics, 2), "a frame ring of the other thread");
  double longest = 0;
  int stood = 0;
  for (int turn = 0; turn < 3; ++turn) {
    g_held.store(0);
    g_held_until.store(now_ms() + 500);
    std::atomic<bool> shown{false};
    std::thread shows([&] {
      expect(present_frames(device, chain, frames, 1) == 1, "a present while the window manager stands");
      shown.store(true);
    });
    while (!g_held.load() && !shown.load()) std::this_thread::yield();
    stood += g_held.load() > 0;
    const auto begun = std::chrono::steady_clock::now();
    for (int i = 0; i < 2; ++i) {
      others.begin();
      expect(others.submit() != 0, "a submit while the window manager stands");
    }
    longest = std::max(longest, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count());
    shows.join();
  }
  g_held_until.store(0);
  std::printf("   two submits while the window manager stood for 500 ms (%d of 3 times): %.1f ms at most\n", stood, longest);
  expect(longest < 300.0, "submits do not wait for a window manager that stands");
  surface.asks_window = true;
  redirect(GetModuleHandleA("dwmapi.dll"), ours, real);
  redirect(GetModuleHandleA(nullptr), ours, real);
  others.destroy();
}
#else
void test_standing_window(Device&, Surface&, Swapchain&, FrameRing&, bool) {}
#endif

// The driver's word for a picture that is on the screen, by the first form of the extension and by the second.
void test_seen(Instance& instance, int32_t index) {
  constexpr uint32_t kPictures = 8;
  TestWindow window;
  if (!window.create(640, 360)) return;
  for (const uint8_t form : {1, 2}) {
    std::string error;
    Surface surface;
    Device device;
    Swapchain chain;
    FrameRing frames;
    DeviceConfig config;
    config.index = index;
    config.surface = &surface;
    config.seen_times = form;
    expect(surface.create(instance, window.handle, &error) && device.create(instance, config, &error) &&
               chain.create(device, surface, SwapchainConfig(), 640, 360, &error) && frames.create(device, device.graphics, 2),
           "what the test of the screen's word needs");
    if (chain.handle) {
      expect(device.features.present_wait_2 == (form == 2 && device.features.present_wait), "the form that was asked for");
      expect(device.features.present_wait || !chain.tells(), "a swap chain tells nothing that the device cannot");
      const int shown = present_frames(device, chain, frames, kPictures, 1);
      const auto begin = std::chrono::steady_clock::now();
      uint32_t told = 0;
      for (uint64_t id = 1; id <= kPictures && chain.tells(); ++id) told += chain.wait_until_seen(id, 250000000ull);
      std::printf("   the screen's word, form %u: %s, %d of %u pictures presented, %u told within %.1f ms\n", form,
                  chain.tells() ? "there" : "not on this PC", shown, kPictures, told,
                  std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count());
      expect(shown == int(kPictures), "pictures with a number are presented");
      expect(!chain.tells() || told == kPictures, "the driver tells of each picture");
      expect(!chain.wait_until_seen(kPictures + 1, 1000000ull), "and not of one that nobody presented");
    }
    frames.destroy();
    chain.destroy();
    device.destroy();
    surface.destroy();
  }
  window.destroy();
}

void test_swapchain(Instance& instance, int32_t index, bool fifo, bool one_queue, bool ask, bool hand_over,
                    bool recorder_alone = false) {
  TestWindow window;
  if (!window.create(640, 360)) {
    std::printf("-- swap chain: no window system here (skipped)\n");
    return;
  }
  std::printf("-- swap chain on a hidden window%s\n", recorder_alone ? ", one queue for everything" : "");
  std::string error;
  Surface surface;
  if (!surface.create(instance, window.handle, &error)) {
    expect(false, "surface");
    window.destroy();
    return;
  }
  Device device;
  DeviceConfig config;
  config.index = index;
  config.surface = &surface;
  config.own_present_queue = !one_queue;
  if (!device.create(instance, config, &error)) {
    expect(false, "device with a surface");
    surface.destroy();
    window.destroy();
    return;
  }
  if (!recorder_alone) {
    Swapchain chain;
    SwapchainConfig sc;
    // No wait for the display in the test (FIFO when the surface lacks it), unless --fifo.
    sc.mode = fifo ? VK_PRESENT_MODE_FIFO_KHR : VK_PRESENT_MODE_IMMEDIATE_KHR;
    expect(chain.create(device, surface, sc, 640, 360, &error), "swap chain");
    FrameRing frames;
    expect(frames.create(device, device.graphics, 2), "frame ring for the swap chain");
    const VkExtent2D first = chain.extent;
    const int a = chain.handle ? present_frames(device, chain, frames, 6) : 0;
    std::printf("   swap chain %u: %ux%u, %zu images, %d of 6 frames presented\n", chain.generation, first.width,
                first.height, chain.images.size(), a);
    expect(a == 6, "frames presented before the resize");
    window.resize(800, 450);
    expect(chain.rebuild(800, 450, &error), "swap chain rebuild after a resize");
    const int b = chain.handle ? present_frames(device, chain, frames, 6) : 0;
    std::printf("   swap chain %u: %ux%u, %zu images, %d of 6 frames presented\n", chain.generation, chain.extent.width,
                chain.extent.height, chain.images.size(), b);
    expect(b == 6, "frames presented after the rebuild");
    expect(chain.generation == 2, "the rebuild made a new swap chain");
    expect(chain.extent.width == 800 && chain.extent.height == 450, "the new swap chain has the new size");
    if (chain.handle) test_standing_present(device, chain, frames, one_queue);
    if (chain.handle) test_standing_window(device, surface, chain, frames, ask);
    frames.destroy();
    chain.destroy();
  }
  // Khronos' layer, asked to look at the order of the work too, names what a recorder on a queue of its own does: nothing
  // but the queue's order keeps the present behind its copy. That is another program's, and the test only plays it.
  const uint32_t before = device.instance->errors.load();
  test_recorder(device, surface, hand_over);
  if (device.presenter.valid()) g_recorders_errors += device.instance->errors.load() - before;
  device.destroy();
  surface.destroy();
  window.destroy();
}

}  // namespace

// What the shaders' configuration asks before it chooses how to multiply (../../shaders/translator_config.h). Last of
// all: another card stays for the rest of the process.
void test_float_rules(int32_t index) {
  std::printf("-- the float rules, and whose driver it is\n");
  bool here = false;
  VkDriverId own = VkDriverId(0);
  for (const char* words : {"", "driver=3", "no_extensions", "no_options", "api=1.1"}) {
    Instance instance;
    InstanceConfig ic;
    ic.pretend = words;
    Device device;
    DeviceConfig dc;
    dc.index = index;
    std::string error;
    if (!instance.create(ic, &error) || !device.create(instance, dc, &error)) {
      std::printf("FAIL as \"%s\": %s\n", words, error.c_str());
      ++g_failures;
      continue;
    }
    const bool newer = device.api >= VK_API_VERSION_1_2, one = device.features.float_controls_2;
    if (!*words) {
      here = one, own = device.driver_id;
      std::printf("   driver %d, each operation has a rule of its own: %s\n", int(own), here ? "yes" : "no");
      expect(!newer || own, "a driver of Vulkan 1.2 says whose it is");
      expect(!one || device.features.float_preserve_32, "rules for each operation where a zero can keep its sign");
    } else if (std::string(words) == "driver=3") {
      expect(!newer || device.driver_id == VK_DRIVER_ID_MESA_RADV, "another driver by its number");
      expect(one == here, "and nothing else is another");
    } else {
      expect(!one, "a driver without the extension, the feature or Vulkan 1.2: one rule for a whole shader");
      expect(device.driver_id == (newer ? own : VkDriverId(0)), "whose driver it is, where it can be asked");
    }
  }
}

// What the card was at when it was lost (trail.h). The card waits in the middle of a command buffer for a word of ours, and
// meanwhile the trail is asked: it names what was under way, and not what was done or what came after.
std::string g_trail_said;
void test_trail(int32_t index) {
  Instance instance;
  InstanceConfig ic;
  ic.addresses = true;
  std::string error;
  if (!instance.create(ic, &error)) return expect(false, "trail: an instance");
  Device device;
  DeviceConfig dc;
  dc.index = index;
  dc.tell_fault = dc.careful = DeviceConfig::On::kAll;
  g_trail_said.clear();
  set_log([](int, const char* text) { g_trail_said += text, g_trail_said += '\n'; });
  const bool made = device.create(instance, dc, &error);
  set_log(nullptr);
  expect(made, "trail: a device with all of it on");
  if (!made) return;
  const bool steps = g_trail_said.find("what it was at not") == std::string::npos;
  const bool places = g_trail_said.find("what lay there not") == std::string::npos;
  std::printf("trail: steps %s, places %s, reads past an edge %s\n", steps ? "yes" : "no", places ? "yes" : "no",
              device.features.careful ? "give zeros" : "as the driver likes");
  if (!steps) return;
  const auto get = instance.fn.vkGetDeviceProcAddr;
#define TRAIL_FN(name) const auto name = reinterpret_cast<PFN_##name>(get(device.handle, #name))
  TRAIL_FN(vkCreateEvent);
  TRAIL_FN(vkSetEvent);
  TRAIL_FN(vkDestroyEvent);
  TRAIL_FN(vkCmdWaitEvents);
#undef TRAIL_FN
  VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  info.size = 4096;
  info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  VkBuffer buffers[4];
  VkMemoryRequirements needs{};
  for (VkBuffer& b : buffers) {
    expect(device.fn.vkCreateBuffer(device.handle, &info, nullptr, &b) == VK_SUCCESS, "trail: a buffer");
    device.fn.vkGetBufferMemoryRequirements(device.handle, b, &needs);
  }
  const VkDeviceSize each = (needs.size + needs.alignment - 1) / needs.alignment * needs.alignment;
  VkMemoryAllocateInfo from{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  from.allocationSize = 4 * each;
  while (!(needs.memoryTypeBits >> from.memoryTypeIndex & 1)) ++from.memoryTypeIndex;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  expect(device.fn.vkAllocateMemory(device.handle, &from, nullptr, &memory) == VK_SUCCESS, "trail: memory");
  const char* const names[] = {"the source", "the first", "the second", "the third"};
  for (int i = 0; i < 4; ++i) {
    device.fn.vkBindBufferMemory(device.handle, buffers[i], memory, i * each);
    device.name(VK_OBJECT_TYPE_BUFFER, uint64_t(buffers[i]), names[i]);
  }
  VkEventCreateInfo event_info{VK_STRUCTURE_TYPE_EVENT_CREATE_INFO};
  VkEvent event = VK_NULL_HANDLE;
  expect(vkCreateEvent(device.handle, &event_info, nullptr, &event) == VK_SUCCESS, "trail: an event");
  {
    CommandPool pool;
    expect(pool.create(device, device.graphics), "trail: a pool");
    const VkCommandBuffer cb = pool.begin();
    const VkBufferCopy whole{0, 0, 4096};
    device.fn.vkCmdCopyBuffer(cb, buffers[0], buffers[1], 1, &whole);
    VkMemoryBarrier all{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_HOST_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT};
    vkCmdWaitEvents(cb, 1, &event, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 1, &all, 0, nullptr, 0,
                    nullptr);
    device.fn.vkCmdCopyBuffer(cb, buffers[0], buffers[2], 1, &whole);
    device.fn.vkCmdCopyBuffer(cb, buffers[0], buffers[3], 1, &whole);
    const uint64_t point = pool.submit(cb);
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    g_trail_said.clear();
    set_log([](int, const char* text) { g_trail_said += text, g_trail_said += '\n'; });
    tell_trail();
    vkSetEvent(device.handle, event);
    const bool passed = device.graphics.wait(point);
    const std::string during = g_trail_said;
    g_trail_said.clear();
    tell_trail();
    tell_address(1, 0);
    set_log(nullptr);
    std::printf("%s%s", during.c_str(), g_trail_said.c_str());
    expect(passed, "trail: the card goes on after the word");
    // A card may take the wait at its front end, and then it has not come to the second copy yet.
    expect(during.find("command buffers that it began are done") == std::string::npos, "trail: something is under way");
    expect(during.find("(done): copy 'the first'") != std::string::npos, "trail: the first copy is done, by its name");
    expect(g_trail_said.find("are done") != std::string::npos, "trail: nothing is under way after it");
    if (places) expect(g_trail_said.find("the next above") != std::string::npos, "trail: it knows what lies where");
  }
  vkDestroyEvent(device.handle, event, nullptr);
  for (VkBuffer b : buffers) device.fn.vkDestroyBuffer(device.handle, b, nullptr);
  device.fn.vkFreeMemory(device.handle, memory, nullptr);
}

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);  // nothing is lost should the program stand
  bool validation = true;
  bool window = true;
  bool fifo = false;
  bool one_queue = false;
  bool ask = true, hand_over = true;
  int32_t index = -1;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--no-validation")) validation = false;
    else if (!std::strcmp(argv[i], "--no-window")) window = false;
    else if (!std::strcmp(argv[i], "--fifo")) fifo = true;
    else if (!std::strcmp(argv[i], "--one-queue")) one_queue = true;
    else if (!std::strcmp(argv[i], "--no-ask")) ask = false;
    else if (!std::strcmp(argv[i], "--no-hand-over")) hand_over = false;
    else if (!std::strcmp(argv[i], "--trail")) {  // that test alone
      test_trail(-1);
      return std::printf("%d checks, %d failed\n", g_checks, g_failures), g_failures ? 1 : 0;
    }
    else if (!std::strcmp(argv[i], "--device") && i + 1 < argc) index = int32_t(std::atoi(argv[++i]));
  }

  test_choice();
  test_slow_card();
#if defined(_WIN32)
  test_own_threads();
#endif
  test_later();
  test_memory_later();
  g_checks += test_pool(g_failures);
  test_trail(index);

  Instance instance;
  InstanceConfig ic;
  ic.application = "bf backend test";
  ic.validation = validation;
  ic.debug_utils = true;  // the messenger counts what the driver says too, and objects get names
  std::string error;
  if (!instance.create(ic, &error)) {
    std::printf("FAIL instance: %s\n", error.c_str());
    return 2;
  }
  const uint32_t loaders = instance.warnings.load();  // of a driver on this PC that does not start, and is not used
  {
    Device device;
    DeviceConfig dc;
    dc.index = index;
    dc.bind_wait = false;  // the way before, where a submit waits for the memory
    expect(device.create(instance, dc, &error), "device with timeline semaphores where it has them");
    if (device.handle) {
      VkPhysicalDeviceFeatures2 has{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
      instance.fn.vkGetPhysicalDeviceFeatures2(device.physical, &has);
      expect(device.features.robust_buffers == (has.features.robustBufferAccess == VK_TRUE &&
                                                device.driver_id != VK_DRIVER_ID_AMD_PROPRIETARY),
             "robust buffers where the device has them, but for AMD's own driver for Windows");
      test_core(device, "default device");
      test_places(device);
      test_sparse(device, "the card waits");
      test_open_word(device);
      test_held(device);
      test_stop(device);
      test_sparse(device, "after the stop");
      test_fallback_sampler(device);
      test_lost(device, "timeline semaphores");
    }
  }
  {
    std::printf("-- binds that the processor waits for\n");
    DeviceConfig dc;
    dc.index = index;
    test_binder(instance, dc);
  }
  {
    Device device;
    DeviceConfig dc;
    dc.index = index;
    dc.timeline = false;
    dc.robust_buffers = false;
    expect(device.create(instance, dc, &error), "device with host fences only");
    if (device.handle) {
      expect(!device.features.robust_buffers, "robust buffers are left out where nobody wants them");
      expect(!device.graphics.timeline, "host fences only: no timeline");
      test_core(device, "host fences only");
      expect(!device.features.sparse_buffers, "host fences only: no sparse buffers, their binds need a timeline");
      test_lost(device, "host fences only");
    }
  }
  {
    DeviceConfig dc;
    dc.index = index;
    dc.memory_later = true;
    dc.bind_wait = false;
    test_let_go(instance, dc, false);
    test_let_go(instance, dc, true);
  }
  test_next_card(instance);
  test_full_card(instance, index);
  test_end_of_watch(instance, index);
  if (window) test_swapchain(instance, index, fifo, one_queue, ask, hand_over);
  if (window && !one_queue) test_swapchain(instance, index, fifo, true, ask, hand_over, true);  // a card with one queue
  if (window) test_seen(instance, index);
  test_float_rules(index);
  test_memory_asked(index);
  test_store(index);
  // Last, since the driver keeps what it makes. Khronos' layer has a word for a device that nobody destroys.
  if (!instance.validation) {
    std::printf("-- the end while a bind stands\n");
    DeviceConfig dc;
    dc.index = index;
    test_binder_end(instance, dc);
  }

  if (instance.validation)
    std::printf("validation layer: on, %u warnings, %u errors, %u of them the recorder's\n", instance.warnings.load(),
                instance.errors.load(), g_recorders_errors);
  else
    std::printf("validation layer: %s\n", instance.validation_present ? "off" : "absent on this PC (not installed)");
  expect(instance.warnings.load() == loaders && instance.errors.load() == g_recorders_errors, "no message from the layer or the driver");
  std::printf("%s: %d checks, %d failed\n", g_failures ? "FAILED" : "PASSED", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
