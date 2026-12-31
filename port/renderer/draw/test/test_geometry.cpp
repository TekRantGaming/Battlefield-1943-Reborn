// The test of the geometry buffers (task T-0041, point 1): our Geometry on the real Vulkan backend, on the GPU.
//
// A model keeps one byte for each byte of guest memory: what the guest buffer must hold. Random rounds write guest
// memory on the CPU, announce some of the writes and not others, upload random ranges and the index ranges of
// random draws through Geometry, and read the guest buffer back from the GPU to compare it with the model byte for
// byte. The model is per byte and does not use BufferUploads: a byte is copied when it was never copied or when an
// announcement after its last copy covered it.
//
// Random draws go through Primitives (NativeXRenderer's capabilities) and Geometry's index binding, and are drawn
// on the GPU by a vertex shader of our own that marks each vertex index it is run for in a storage buffer. The set
// of marked indices must equal the set the bound index data holds (the model's bytes for the guest's own indices,
// the converted and built in data otherwise). So the buffer, the offset, the index type, the copies and the
// barriers are proven on the device, not only the numbers of the binding.
//
// All of it runs with a sparse guest buffer, which has memory where something was written alone, and with a whole one.
// The memory the sparse one gets is dirty here, and many short runs begin with none of it: the model expects zeros.
//
// Usage: test_geometry [--seed N] [--rounds N] [--staging BYTES] [--validation] [--device N]
// Exit code 0 when every check passed.
#include "other_card.h"
#include "../src/geometry.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace bf::render;
using namespace bf::render::draw;
using backend::Allocator;
using backend::Buffer;
using backend::CommandPool;
using backend::Device;
using backend::MemoryUse;
namespace resources = bf::resources;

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

constexpr uint32_t kGuestBytes = 16u << 20;      // the test's guest memory
constexpr uint32_t kIndexBegin = 4u << 20;       // where index data lives: 32 bit words below 2^16
constexpr uint32_t kIndexEnd = 8u << 20;
constexpr uint32_t kSeenEntries = 1u << 18;      // vertex indices the shader can mark
constexpr uint32_t kDrawsPerBatch = 16;

// A vertex shader, assembled here: seen[gl_VertexIndex] = 1, position (0, 0, 0, 1), point size 1. SPIR-V 1.0, a
// storage buffer as a Uniform BufferBlock at set 0, binding 0.
std::vector<uint32_t> marking_shader() {
  std::vector<uint32_t> w = {0x07230203, 0x00010000, 0, 27, 0};
  auto op = [&](uint32_t code, std::initializer_list<uint32_t> args) {
    w.push_back(uint32_t(args.size() + 1) << 16 | code);
    w.insert(w.end(), args);
  };
  op(17, {1});                                   // OpCapability Shader
  op(14, {0, 1});                                // OpMemoryModel Logical GLSL450
  op(15, {0, 23, 0x6E69616D, 0, 12, 14, 16});    // OpEntryPoint Vertex %23 "main" %12 %14 %16
  op(71, {12, 11, 42});                          // OpDecorate %12 BuiltIn VertexIndex
  op(71, {14, 11, 0});                           // OpDecorate %14 BuiltIn Position
  op(71, {16, 11, 1});                           // OpDecorate %16 BuiltIn PointSize
  op(71, {7, 6, 4});                             // OpDecorate %7 ArrayStride 4
  op(72, {8, 0, 35, 0});                         // OpMemberDecorate %8 0 Offset 0
  op(71, {8, 3});                                // OpDecorate %8 BufferBlock
  op(71, {10, 34, 0});                           // OpDecorate %10 DescriptorSet 0
  op(71, {10, 33, 0});                           // OpDecorate %10 Binding 0
  op(19, {1});                                   // %1 void
  op(33, {2, 1});                                // %2 function void
  op(21, {3, 32, 0});                            // %3 uint
  op(21, {4, 32, 1});                            // %4 int
  op(22, {5, 32});                               // %5 float
  op(23, {6, 5, 4});                             // %6 vec4
  op(29, {7, 3});                                // %7 uint[]
  op(30, {8, 7});                                // %8 struct { uint[] }
  op(32, {9, 2, 8});                             // %9 pointer Uniform %8
  op(59, {9, 10, 2});                            // %10 variable Uniform
  op(32, {11, 1, 4});                            // %11 pointer Input int
  op(59, {11, 12, 1});                           // %12 variable Input (VertexIndex)
  op(32, {13, 3, 6});                            // %13 pointer Output vec4
  op(59, {13, 14, 3});                           // %14 variable Output (Position)
  op(32, {15, 3, 5});                            // %15 pointer Output float
  op(59, {15, 16, 3});                           // %16 variable Output (PointSize)
  op(32, {17, 2, 3});                            // %17 pointer Uniform uint
  op(43, {4, 18, 0});                            // %18 int 0
  op(43, {3, 19, 1});                            // %19 uint 1
  op(43, {5, 20, 0});                            // %20 float 0
  op(43, {5, 21, 0x3F800000});                   // %21 float 1
  op(44, {6, 22, 20, 20, 20, 21});               // %22 vec4 (0, 0, 0, 1)
  op(54, {1, 23, 0, 2});                         // %23 function main
  op(248, {24});                                 // %24 label
  op(61, {4, 25, 12});                           // %25 = load VertexIndex
  op(65, {17, 26, 10, 18, 25});                  // %26 = &seen[%25]
  op(62, {26, 19});                              // store 1
  op(62, {14, 22});                              // Position
  op(62, {16, 21});                              // PointSize
  op(253, {});                                   // return
  op(56, {});                                    // function end
  return w;
}

// The marking pipelines: point lists without restart, line strips with restart. No rasterization.
struct Marker {
  Device* device = nullptr;
  VkShaderModule module = VK_NULL_HANDLE;
  VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  VkDescriptorSet set = VK_NULL_HANDLE;
  VkRenderPass pass = VK_NULL_HANDLE;
  VkFramebuffer framebuffer = VK_NULL_HANDLE;
  VkPipeline points = VK_NULL_HANDLE;
  VkPipeline strips = VK_NULL_HANDLE;

  bool create(Device& d, VkBuffer seen) {
    device = &d;
    const auto& fn = d.fn;
    const std::vector<uint32_t> code = marking_shader();
    VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    mi.codeSize = code.size() * 4;
    mi.pCode = code.data();
    if (fn.vkCreateShaderModule(d.handle, &mi, nullptr, &module) != VK_SUCCESS) return false;
    VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    si.bindingCount = 1;
    si.pBindings = &binding;
    if (fn.vkCreateDescriptorSetLayout(d.handle, &si, nullptr, &set_layout) != VK_SUCCESS) return false;
    VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    li.setLayoutCount = 1;
    li.pSetLayouts = &set_layout;
    if (fn.vkCreatePipelineLayout(d.handle, &li, nullptr, &layout) != VK_SUCCESS) return false;
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.maxSets = 1;
    pi.poolSizeCount = 1;
    pi.pPoolSizes = &size;
    if (fn.vkCreateDescriptorPool(d.handle, &pi, nullptr, &pool) != VK_SUCCESS) return false;
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = pool;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &set_layout;
    if (fn.vkAllocateDescriptorSets(d.handle, &ai, &set) != VK_SUCCESS) return false;
    VkDescriptorBufferInfo bi{seen, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    write.pBufferInfo = &bi;
    fn.vkUpdateDescriptorSets(d.handle, 1, &write, 0, nullptr);
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    VkRenderPassCreateInfo ri{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    ri.subpassCount = 1;
    ri.pSubpasses = &subpass;
    if (fn.vkCreateRenderPass(d.handle, &ri, nullptr, &pass) != VK_SUCCESS) return false;
    VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fi.renderPass = pass;
    fi.width = fi.height = fi.layers = 1;
    if (fn.vkCreateFramebuffer(d.handle, &fi, nullptr, &framebuffer) != VK_SUCCESS) return false;
    return make(VK_PRIMITIVE_TOPOLOGY_POINT_LIST, false, points) &&
           make(VK_PRIMITIVE_TOPOLOGY_LINE_STRIP, true, strips);
  }

  bool make(VkPrimitiveTopology topology, bool restart, VkPipeline& out) {
    VkPipelineShaderStageCreateInfo stage{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    stage.stage = VK_SHADER_STAGE_VERTEX_BIT;
    stage.module = module;
    stage.pName = "main";
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = topology;
    ia.primitiveRestartEnable = restart ? VK_TRUE : VK_FALSE;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.rasterizerDiscardEnable = VK_TRUE;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.lineWidth = 1.0f;
    VkGraphicsPipelineCreateInfo gi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gi.stageCount = 1;
    gi.pStages = &stage;
    gi.pVertexInputState = &vi;
    gi.pInputAssemblyState = &ia;
    gi.pRasterizationState = &rs;
    gi.layout = layout;
    gi.renderPass = pass;
    return device->fn.vkCreateGraphicsPipelines(device->handle, VK_NULL_HANDLE, 1, &gi, nullptr, &out) == VK_SUCCESS;
  }

  void destroy() {
    if (!device) return;
    const auto& fn = device->fn;
    VkDevice h = device->handle;
    if (points) fn.vkDestroyPipeline(h, points, nullptr);
    if (strips) fn.vkDestroyPipeline(h, strips, nullptr);
    if (framebuffer) fn.vkDestroyFramebuffer(h, framebuffer, nullptr);
    if (pass) fn.vkDestroyRenderPass(h, pass, nullptr);
    if (pool) fn.vkDestroyDescriptorPool(h, pool, nullptr);
    if (layout) fn.vkDestroyPipelineLayout(h, layout, nullptr);
    if (set_layout) fn.vkDestroyDescriptorSetLayout(h, set_layout, nullptr);
    if (module) fn.vkDestroyShaderModule(h, module, nullptr);
    device = nullptr;
  }
};

void barrier(Device& d, VkCommandBuffer cmd, VkPipelineStageFlags from_stage, VkAccessFlags from,
             VkPipelineStageFlags to_stage, VkAccessFlags to) {
  VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  b.srcAccessMask = from;
  b.dstAccessMask = to;
  d.fn.vkCmdPipelineBarrier(cmd, from_stage, to_stage, 0, 1, &b, 0, nullptr, 0, nullptr);
}

uint32_t read_le(const uint8_t* p, bool wide) {
  return wide ? uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24
              : uint32_t(p[0]) | uint32_t(p[1]) << 8;
}

// The per byte model of the guest buffer.
struct Model {
  std::vector<uint8_t> physical;   // guest memory, as the CPU sees it
  std::vector<uint8_t> mirror;     // what the guest buffer must hold
  std::vector<uint32_t> announced; // the number of the last announcement over the byte, 0 if none
  std::vector<uint32_t> copied;    // 1 + the announcement number current at the byte's last copy, 0 if never

  void init() {
    physical.assign(kGuestBytes, 0);
    mirror.assign(kGuestBytes, 0);
    announced.assign(kGuestBytes, 0);
    copied.assign(kGuestBytes, 0);
  }
  // An upload of [begin, end) at announcement number `now`. Returns the bytes that must be copied.
  uint64_t upload(uint32_t begin, uint32_t end, uint32_t now) {
    uint64_t bytes = 0;
    for (uint32_t i = begin; i < end; ++i) {
      if (copied[i] == 0 || announced[i] > copied[i] - 1) {
        mirror[i] = physical[i];
        copied[i] = now + 1;
        ++bytes;
      }
    }
    return bytes;
  }
};

// A draw drawn on the GPU, and the indices it must mark.
struct Checked {
  uint32_t slot;
  std::vector<uint8_t> want;  // one byte per vertex index
  bool restart;
  IndexSource source;
  uint32_t count;
};

struct Counts {
  uint64_t alone = 0;
  uint64_t draws = 0, refused = 0, no_binding = 0, drawn = 0, out_of_range = 0, empty = 0;
  uint64_t by_source[5] = {};
  uint64_t uploads = 0, upload_bytes = 0, announces = 0, silent_writes = 0, mirror_checks = 0, batches = 0;
  uint64_t early = 0, late = 0, gpu_writes = 0;  // parts copied in front of their submit, and not; writes of the card
};

const uint8_t kTypes[] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x08, 0x0C, 0x0D};

// Leaves a block of the card's memory in the allocator that holds something other than zeros.
void make_dirty(Device& device, Allocator& allocator) {
  Buffer buffer;
  CommandPool pool;
  const bool ok = allocator.make_buffer(VkDeviceSize(24) << 20, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::kDevice,
                                        buffer) &&
                  pool.create(device, device.graphics);
  if (ok) {
    const VkCommandBuffer cmd = pool.begin();
    device.fn.vkCmdFillBuffer(cmd, buffer.handle, 0, VK_WHOLE_SIZE, 0xCDCDCDCDu);
    device.graphics.wait(pool.submit(cmd));
  }
  expect(ok, "a dirty block of memory");
  pool.destroy();
  allocator.destroy(buffer);
}

int run(Device& device, uint32_t seed, uint32_t rounds, VkDeviceSize staging, bool sparse) {
  std::mt19937 rng(seed);
  auto pick = [&](uint32_t n) { return uint32_t(rng() % n); };
  Allocator allocator;
  if (!allocator.create(device)) {
    expect(false, "allocator");
    return 1;
  }
  make_dirty(device, allocator);
  Primitives primitives;  // NativeXRenderer's capabilities
  Geometry geometry;
  GeometryConfig config;
  config.guest_bytes = kGuestBytes;
  config.staging_bytes = staging;
  config.converted_bytes = 1u << 20;  // small, so that some frames overflow it
  config.sparse = sparse;
  std::string error;
  if (!geometry.create(device, allocator, device.graphics, primitives, config, &error)) {
    std::printf("FAIL geometry: %s\n", error.c_str());
    ++g_failures;
    return 1;
  }
  Buffer seen, seen_back, guest_back, converted_back, builtin_back;
  expect(allocator.make_buffer(kSeenEntries * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                                     VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                               MemoryUse::kDevice, seen),
         "seen buffer");
  expect(allocator.make_buffer(VkDeviceSize(kSeenEntries) * 4 * kDrawsPerBatch, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                               MemoryUse::kReadback, seen_back),
         "seen readback");
  expect(allocator.make_buffer(kGuestBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::kReadback, guest_back),
         "guest readback");
  expect(allocator.make_buffer(config.converted_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::kReadback,
                               converted_back),
         "converted readback");
  expect(allocator.make_buffer(primitives.builtin().size(), VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::kReadback,
                               builtin_back),
         "built in readback");
  Marker marker;
  const bool draws_on_gpu = device.features.vertex_pipeline_stores_and_atomics;
  if (draws_on_gpu) expect(marker.create(device, seen.handle), "marking pipelines");
  else std::printf("-- the device has no vertexPipelineStoresAndAtomics: the draws are not run on the GPU\n");

  CommandPool pool;
  expect(pool.create(device, device.graphics), "command pool");
  const auto& fn = device.fn;

  // The built in buffer, copied at create.
  {
    VkCommandBuffer cmd = pool.begin();
    VkBufferCopy region{0, 0, primitives.builtin().size()};
    fn.vkCmdCopyBuffer(cmd, geometry.builtin_buffer(), builtin_back.handle, 1, &region);
    barrier(device, cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
            VK_ACCESS_HOST_READ_BIT);
    const uint64_t point = pool.submit(cmd);
    expect(point && device.graphics.wait(point), "built in readback submit");
    allocator.invalidate(builtin_back.memory);
    expect(!std::memcmp(builtin_back.data(), primitives.builtin().data(), primitives.builtin().size()),
           "the built in buffer holds Primitives' built in indices");
  }

  resources::DirtyRanges dirty;
  resources::BufferUploads uploads(dirty);
  Model model;
  model.init();
  Counts counts;

  // The batch's draws with guest indices: some are drawn again, and some of the writes go into what they read.
  std::vector<GuestDraw> earlier;
  std::vector<resources::Range> earlier_reads;

  auto cpu_write = [&]() {
    const bool into_read = !earlier_reads.empty() && pick(3) == 0;
    const bool index_area = into_read || pick(2) == 0;
    uint32_t begin, size;
    if (index_area) {
      begin = kIndexBegin + 4 * pick((kIndexEnd - kIndexBegin) / 4 - 1);
      if (into_read) {
        const resources::Range& r = earlier_reads[pick(uint32_t(earlier_reads.size()))];
        begin = (r.begin & ~3u) + 4 * pick((r.end - r.begin) / 4 + 1);
        if (begin > kIndexEnd - 4) begin = kIndexEnd - 4;
      }
      size = 4 * (1 + pick(pick(4) ? 64 : 16384));
      if (begin + size > kIndexEnd) size = kIndexEnd - begin;
      for (uint32_t i = 0; i < size; i += 4) {
        // Index words: below 2^16, now and then all ones (a reset index of 16 bit draws).
        const uint32_t v = pick(64) ? pick(pick(2) ? 1024 : 65536) : 0xFFFF;
        std::memcpy(&model.physical[begin + i], &v, 4);
      }
    } else {
      begin = pick(kGuestBytes - 1);
      size = 1 + pick(pick(4) ? 256 : 65536);
      if (begin >= kIndexBegin && begin < kIndexEnd) begin = kIndexEnd + pick(kGuestBytes - kIndexEnd - 1);
      if (begin + size > kGuestBytes) size = kGuestBytes - begin;
      if (begin < kIndexBegin && begin + size > kIndexBegin) size = kIndexBegin - begin;
      for (uint32_t i = 0; i < size; ++i) model.physical[begin + i] = uint8_t(rng());
    }
    if (pick(5) == 0) {
      ++counts.silent_writes;  // a write no call announces: the guest buffer keeps the old bytes
      return;
    }
    // The announcement covers the write, now and then with a little more on each side.
    uint32_t a = begin, b = begin + size;
    if (pick(4) == 0) {
      a = a > 64 ? a - pick(64) : 0;
      b = b + pick(64) < kGuestBytes ? b + pick(64) : kGuestBytes;
    }
    const uint64_t number = dirty.announce(a, b - a, resources::Source::kOther);
    for (uint32_t i = a; i < b; ++i) model.announced[i] = uint32_t(number);
    ++counts.announces;
  };

  // Most batches copy in front of their submit what no draw of theirs read before (Geometry::set_front). A copy that
  // comes too early shows in the marks of the draws before it.
  bool in_front = false;
  VkCommandBuffer front = VK_NULL_HANDLE;
  auto upload = [&](VkCommandBuffer cmd, uint32_t begin, uint32_t end) {
    const uint32_t now = uint32_t(dirty.now());
    const uint64_t want = end > begin ? model.upload(begin, end, now) : 0;
    bool ok = false;
    uint64_t got = 0;
    if (in_front) {
      std::vector<resources::Range> parts, late;
      geometry.take_guest(uploads, begin, end, parts, &late);
      for (const resources::Range& r : parts) got += r.end - r.begin;
      expect(geometry.upload_in_front(parts, model.physical.data(), &ok), "a command buffer in front");
      bool late_ok = true;
      if (!late.empty()) got += geometry.upload_parts(cmd, late, model.physical.data(), &late_ok);
      ok = ok && late_ok;
      counts.early += parts.size();
      counts.late += late.size();
    } else {
      got = geometry.upload_guest(cmd, uploads, begin, end, model.physical.data(), &ok);
    }
    expect(ok, "upload_guest ok");
    expect(got == want, "upload_guest copies the bytes the per byte model says");
    ++counts.uploads;
    counts.upload_bytes += got;
  };

  auto random_draw = [&]() {
    GuestDraw d;
    const uint32_t type = kTypes[pick(sizeof(kTypes))];
    const bool is_auto = pick(5) == 0;
    const bool wide = pick(2) == 0;
    uint32_t count = pick(8) ? 1 + pick(pick(2) ? 64 : 3000) : pick(65536);
    d.initiator = type | (is_auto ? 2u : 0u) << 6 | (wide ? 1u : 0u) << 11 | count << 16;
    const uint32_t bytes = count * (wide ? 4 : 2);
    uint32_t base = kIndexBegin + pick(kIndexEnd - kIndexBegin - bytes - 8);
    if (pick(3)) base &= ~3u;
    d.dma_base = base;
    d.dma_size = (pick(8) ? count : pick(count + 1)) | pick(4) << 30;
    d.reset_index = pick(3) ? pick(1024) : 0xFFFF;
    d.mode_control = pick(2) ? 1u << 21 : 0;
    return d;
  };

  uint32_t round = 0;
  while (round < rounds) {
    ++counts.batches;
    VkCommandBuffer cmd = pool.begin();
    in_front = pick(4) != 0;
    front = VK_NULL_HANDLE;
    if (in_front) {
      geometry.set_front([&] {
        if (!front) front = pool.begin();
        return front;
      });
    } else {
      geometry.set_front(nullptr);
    }
    std::vector<Checked> checked;
    earlier.clear();
    earlier_reads.clear();
    while (round < rounds && checked.size() < kDrawsPerBatch) {
      ++round;
      const uint32_t what = pick(10);
      if (what == 0 && pick(4) == 0) {
        // The graphics card writes there, at this place among the draws.
        ++counts.gpu_writes;
        const uint32_t begin = kIndexBegin + 4 * pick((kIndexEnd - kIndexBegin) / 4 - 64);
        uint32_t words[64];
        for (uint32_t& w : words) w = pick(1024);
        expect(geometry.write_guest(cmd, begin, reinterpret_cast<const uint8_t*>(words), sizeof(words)), "write_guest");
        uploads.use(begin, begin + sizeof(words));
        std::memcpy(&model.mirror[begin], words, sizeof(words));
      } else if (what < 4) {
        cpu_write();
      } else if (what < 6) {
        // A vertex range a draw reads.
        uint32_t begin = pick(kGuestBytes);
        uint32_t end = begin + 1 + pick(pick(4) ? 4096 : 1u << 20);
        if (end > kGuestBytes) end = kGuestBytes;
        if (pick(50) == 0) end = kGuestBytes + 4096;  // clipped to the buffer
        upload(cmd, begin, end > kGuestBytes ? kGuestBytes : end);
        if (end > kGuestBytes) {
          // The part past the buffer was dropped by the clip: nothing more to copy.
          const uint64_t again = geometry.upload_guest(cmd, uploads, begin, end, model.physical.data());
          expect(again == 0, "a range past the guest buffer is clipped");
        }
      } else {
        ++counts.draws;
        const GuestDraw d = !earlier.empty() && pick(3) == 0 ? earlier[pick(uint32_t(earlier.size()))] : random_draw();
        HostDraw host;
        Refusal refusal;
        if (!primitives.process(d, model.physical.data(), host, &refusal)) {
          ++counts.refused;
          continue;
        }
        ++counts.by_source[uint32_t(host.source)];
        const resources::Range r = Geometry::index_range(host);
        if (host.source == IndexSource::kGuest || host.source == IndexSource::kBuiltinForGuest) {
          expect(r.begin == host.guest_base && r.end >= r.begin && (r.end > r.begin) == (host.guest_count != 0),
                 "index_range of a draw with guest indices");
        } else {
          expect(r.begin == r.end, "index_range of a draw without guest indices is empty");
        }
        if (r.end > r.begin) {
          upload(cmd, r.begin, r.end);
          earlier.push_back(d);
          earlier_reads.push_back(r);
        }
        bool ok = false;
        if (in_front) {
          expect(geometry.upload_converted_in_front(primitives, &ok), "a command buffer in front");
        } else {
          geometry.upload_converted(cmd, primitives, &ok);
        }
        IndexBinding b;
        IndexProblem problem;
        if (!geometry.index_binding(host, b, &problem)) {
          // Only a frame whose converted indices overflow the buffer may refuse.
          expect(problem == IndexProblem::kConvertedOverflow && !ok, "index_binding refuses only an overflow");
          ++counts.no_binding;
          continue;
        }
        expect(b.count == host.host_count, "binding count");
        expect(b.restart == (host.reset && host.source != IndexSource::kNone), "binding restart");
        expect(b.indexed == (host.source != IndexSource::kNone), "binding indexed");
        // The indices the draw must mark.
        Checked c;
        c.restart = b.restart;
        c.source = host.source;
        c.count = b.count;
        c.want.assign(kSeenEntries, 0);
        bool in_range = true;
        if (!b.indexed) {
          if (b.count > kSeenEntries) in_range = false;
          for (uint32_t i = 0; i < b.count && in_range; ++i) c.want[i] = 1;
        } else {
          const bool wide32 = b.type == VK_INDEX_TYPE_UINT32;
          const uint8_t* data = nullptr;
          if (host.source == IndexSource::kGuest) data = model.mirror.data() + host.guest_base;
          else if (host.source == IndexSource::kConverted) data = primitives.converted().data() + host.offset;
          else data = primitives.builtin().data() + host.offset;
          const uint32_t all_ones = wide32 ? 0xFFFFFFFFu : 0xFFFFu;
          // With restart (line strips here), a vertex alone between two resets makes no line, and the device
          // need not run the shader for it: such a vertex may be marked (2), the others must be (1).
          for (uint32_t i = 0; i < b.count && in_range; ++i) {
            const uint32_t v = read_le(data + i * (wide32 ? 4 : 2), wide32);
            if (b.restart && v == all_ones) continue;
            if (v >= kSeenEntries) {
              in_range = false;
              break;
            }
            bool alone = false;
            if (b.restart) {
              const bool before = i > 0 && read_le(data + (i - 1) * (wide32 ? 4 : 2), wide32) != all_ones;
              const bool after = i + 1 < b.count && read_le(data + (i + 1) * (wide32 ? 4 : 2), wide32) != all_ones;
              alone = !before && !after;
            }
            if (alone) {
              if (!c.want[v]) c.want[v] = 2;
              ++counts.alone;
            } else {
              c.want[v] = 1;
            }
          }
        }
        if (!in_range) {
          ++counts.out_of_range;
          continue;
        }
        if (!b.count) ++counts.empty;
        if (!draws_on_gpu) continue;
        // Clear the marks, draw, copy the marks out.
        fn.vkCmdFillBuffer(cmd, seen.handle, 0, VK_WHOLE_SIZE, 0);
        barrier(device, cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_VERTEX_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT);
        geometry.before_draws(cmd);
        VkRenderPassBeginInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rp.renderPass = marker.pass;
        rp.framebuffer = marker.framebuffer;
        rp.renderArea.extent = {1, 1};
        fn.vkCmdBeginRenderPass(cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
        fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, b.restart ? marker.strips : marker.points);
        fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, marker.layout, 0, 1, &marker.set, 0,
                                   nullptr);
        geometry.bind(cmd, b);
        if (b.indexed) fn.vkCmdDrawIndexed(cmd, b.count, 1, 0, 0, 0);
        else fn.vkCmdDraw(cmd, b.count, 1, 0, 0);
        fn.vkCmdEndRenderPass(cmd);
        barrier(device, cmd, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
        c.slot = uint32_t(checked.size());
        VkBufferCopy region{0, VkDeviceSize(c.slot) * kSeenEntries * 4, VkDeviceSize(kSeenEntries) * 4};
        fn.vkCmdCopyBuffer(cmd, seen.handle, seen_back.handle, 1, &region);
        barrier(device, cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
        ++counts.drawn;
        checked.push_back(std::move(c));
      }
    }
    // Now and then the whole guest buffer and the converted indices are read back.
    const bool check_mirror = counts.batches % 8 == 1 || round >= rounds;
    if (check_mirror) {
      geometry.before_draws(cmd);  // the copies before a read
      VkBufferCopy region{0, 0, kGuestBytes};
      fn.vkCmdCopyBuffer(cmd, geometry.guest_buffer(), guest_back.handle, 1, &region);
      VkBufferCopy cregion{0, 0, config.converted_bytes};
      fn.vkCmdCopyBuffer(cmd, geometry.converted_buffer(), converted_back.handle, 1, &cregion);
    }
    barrier(device, cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
            VK_ACCESS_HOST_READ_BIT);
    if (front) geometry.close_front(front);
    const uint64_t point = pool.submit(cmd, nullptr, 0, nullptr, 0, front);
    expect(point != 0, "submit");
    geometry.submitted(point);
    uploads.submitted();
    expect(device.graphics.wait(point), "wait");
    allocator.invalidate(seen_back.memory);
    for (const Checked& c : checked) {
      const uint32_t* marks = reinterpret_cast<const uint32_t*>(seen_back.data()) + size_t(c.slot) * kSeenEntries;
      uint32_t missing = 0, extra = 0, first = UINT32_MAX;
      for (uint32_t i = 0; i < kSeenEntries; ++i) {
        if (c.want[i] == 2 || (marks[i] != 0) == (c.want[i] != 0)) continue;
        (marks[i] ? extra : missing) += 1;
        if (first == UINT32_MAX) first = i;
      }
      const bool same = !missing && !extra;
      if (!same && g_failures < 20) {
        std::printf("   draw: source %u, %u indices, restart %d: %u not marked, %u marked too, first %u\n",
                    uint32_t(c.source), c.count, int(c.restart), missing, extra, first);
      }
      expect(same, c.restart ? "the strip draw marked the indices bound (restart)" : "the draw marked the indices bound");
    }
    if (check_mirror) {
      ++counts.mirror_checks;
      allocator.invalidate(guest_back.memory);
      allocator.invalidate(converted_back.memory);
      expect(!std::memcmp(guest_back.data(), model.mirror.data(), kGuestBytes),
             "the guest buffer equals the per byte model");
      size_t n = primitives.converted().size();
      if (n > config.converted_bytes) n = size_t(config.converted_bytes);
      expect(!std::memcmp(converted_back.data(), primitives.converted().data(), n),
             "the converted buffer holds the frame's converted indices");
    }
    if (pick(3) == 0) {
      primitives.end_frame();
      geometry.end_frame();
    }
  }

  const Geometry::Stats& s = geometry.stats();
  if (rounds >= 1000) {
    std::printf("seed %u, staging %llu: %u rounds, %llu batches, %llu draws (%llu refused, %llu not bound, %llu out of "
                "the marked range, %llu drawn on the GPU, %llu empty), sources none %llu guest %llu converted %llu "
                "built in %llu and %llu; %llu uploads (%llu bytes), %llu announcements, %llu writes not announced, %llu "
                "full compares, %llu lone strip vertices; geometry: %llu bytes in %llu copies, %llu converted bytes, "
                "%llu own buffers, %llu barriers\n",
                seed, (unsigned long long)staging, rounds, (unsigned long long)counts.batches,
                (unsigned long long)counts.draws, (unsigned long long)counts.refused,
                (unsigned long long)counts.no_binding, (unsigned long long)counts.out_of_range,
                (unsigned long long)counts.drawn, (unsigned long long)counts.empty,
                (unsigned long long)counts.by_source[0], (unsigned long long)counts.by_source[1],
                (unsigned long long)counts.by_source[2], (unsigned long long)counts.by_source[3],
                (unsigned long long)counts.by_source[4], (unsigned long long)counts.uploads,
                (unsigned long long)counts.upload_bytes, (unsigned long long)counts.announces,
                (unsigned long long)counts.silent_writes, (unsigned long long)counts.mirror_checks,
                (unsigned long long)counts.alone,
                (unsigned long long)s.guest_bytes, (unsigned long long)s.guest_copies,
                (unsigned long long)s.converted_bytes, (unsigned long long)s.own_buffers,
                (unsigned long long)s.barriers);
    std::printf("  %llu parts copied in front of their submit, %llu not, %llu writes of the card; %llu MB of the card's "
                "memory\n",
                (unsigned long long)counts.early, (unsigned long long)counts.late,
                (unsigned long long)counts.gpu_writes, (unsigned long long)(geometry.guest_memory() >> 20));
    expect(counts.early > 100 && counts.late > 100, "both ways were taken");
  }

  pool.destroy();
  marker.destroy();
  geometry.destroy();
  for (Buffer* b : {&seen, &seen_back, &guest_back, &converted_back, &builtin_back}) {
    if (b->handle) allocator.destroy(*b);
  }
  allocator.destroy();
  return 0;
}

// The full size: 512 MiB of guest memory as one storage buffer, made, zeroed and freed.
void full_size(Device& device) {
  Allocator allocator;
  expect(allocator.create(device), "allocator (full size)");
  Primitives primitives;
  Geometry geometry;
  std::string error;
  const bool ok = geometry.create(device, allocator, device.graphics, primitives, GeometryConfig(), &error);
  std::printf("full size: %s (maxStorageBufferRange %u)\n", ok ? "512 MiB guest buffer made" : error.c_str(),
              device.properties.limits.maxStorageBufferRange);
  expect(ok, "the 512 MiB guest buffer");
  expect(!ok || geometry.guest_bytes() == Primitives::kPhysicalBytes, "the guest buffer is 512 MiB");
  if (ok && device.features.sparse_buffers) {
    // Memory where something was written, 2 MB at a time, and no more.
    expect(geometry.guest_memory() == 0, "no memory before the first write");
    CommandPool pool;
    expect(pool.create(device, device.graphics), "command pool (full size)");
    const uint8_t four[4] = {1, 2, 3, 4};
    const VkCommandBuffer cmd = pool.begin();
    for (uint32_t address : {0u, 100u << 20, (100u << 20) + 4096, (300u << 20) - 2, (512u << 20) - 4})
      expect(geometry.write_guest(cmd, address, four, 4), "write_guest (full size)");
    const uint64_t point = pool.submit(cmd);
    geometry.submitted(point);
    expect(point && device.graphics.wait(point), "submit (full size)");
    expect(geometry.guest_memory() == VkDeviceSize(10) << 20, "10 MB for writes into five pages of 2 MB");
    expect(!geometry.write_guest(VK_NULL_HANDLE, 512u << 20, four, 4), "no write past the end");
    pool.destroy();
  }
  geometry.destroy();
  expect(allocator.stats().used_bytes == 0, "the memory is given back (full size)");
  allocator.destroy();
}

// Memory that never came (backend::Binder::lost): what was written there is gone, take_lost says where, and the next write has it.
VKAPI_ATTR VkResult VKAPI_CALL no_bind(VkQueue, uint32_t, const VkBindSparseInfo*, VkFence) { return VK_SUCCESS; }
void lost_memory(Device& device) {
  if (!device.binder.on()) return;
  Allocator allocator;
  expect(allocator.create(device), "allocator (lost memory)");
  Primitives primitives;
  Geometry geometry;
  CommandPool pool;
  Buffer back;
  std::string error;
  if (!geometry.create(device, allocator, device.graphics, primitives, GeometryConfig(), &error) ||
      !pool.create(device, device.graphics) ||
      !allocator.make_buffer(8, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::kReadback, back))
    return expect(false, "a geometry (lost memory)");
  constexpr uint32_t kHere = 100u << 20, kThere = 300u << 20;
  // Writes both words, or one, and returns what the card has then.
  const auto write = [&](bool here, bool there, uint32_t word) {
    const VkCommandBuffer cmd = pool.begin();
    const uint32_t words[2] = {word, word + 1};
    const auto bytes = [&](int i) { return reinterpret_cast<const uint8_t*>(&words[i]); };
    if (here) expect(geometry.write_guest(cmd, kHere, bytes(0), 4), "write_guest (lost memory)");
    if (there) expect(geometry.write_guest(cmd, kThere, bytes(1), 4), "write_guest (lost memory)");
    geometry.before_draws(cmd);
    const VkBufferCopy parts[2] = {{kHere, 0, 4}, {kThere, 4, 4}};
    device.fn.vkCmdCopyBuffer(cmd, geometry.guest_buffer(), back.handle, 2, parts);
    barrier(device, cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
            VK_ACCESS_HOST_READ_BIT);
    const uint64_t point = pool.submit(cmd);
    geometry.submitted(point);
    expect(device.graphics.wait(point), "submit (lost memory)");
    allocator.invalidate(back.memory);
    const uint32_t* const got = reinterpret_cast<const uint32_t*>(back.data());
    return std::pair<uint32_t, uint32_t>(got[0], got[1]);
  };
  std::vector<std::pair<uint32_t, uint32_t>> lost;
  const auto take = [&] {
    lost.clear();
    geometry.take_lost([&](uint32_t begin, uint32_t size) { lost.push_back({begin, size}); });
    return lost.size();
  };
  expect(write(true, false, 10) == std::pair(10u, 0u) && take() == 0, "one page has its memory");
  const PFN_vkQueueBindSparse given = std::exchange(device.fn.vkQueueBindSparse, no_bind);
  expect(write(true, true, 20) == std::pair(20u, 0u), "the other one gets none, and the submit goes without");
  expect(take() == 1 && lost[0] == std::pair(kThere, 2u << 20), "its 2 MB are to be written again");
  device.fn.vkQueueBindSparse = given;
  std::this_thread::sleep_for(std::chrono::milliseconds(1100));
  expect(write(false, true, 30) == std::pair(20u, 31u) && take() == 0, "and they are there");
  expect(geometry.guest_memory() == VkDeviceSize(4) << 20, "in the same memory");
  std::printf("lost memory: written again\n");
  pool.destroy();
  geometry.destroy();
  allocator.destroy(back);
  expect(allocator.stats().used_bytes == 0, "the memory is given back (lost memory)");
  allocator.destroy();
}

}  // namespace

int main(int argc, char** argv) {
  std::vector<uint32_t> seeds;
  uint32_t rounds = 20000;
  std::vector<VkDeviceSize> stagings;
  bool validation = false;
  int32_t index = -1;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) seeds.push_back(uint32_t(std::atoi(argv[++i])));
    else if (!std::strcmp(argv[i], "--rounds") && i + 1 < argc) rounds = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--staging") && i + 1 < argc) stagings.push_back(std::strtoull(argv[++i], nullptr, 0));
    else if (!std::strcmp(argv[i], "--validation")) validation = true;
    else if (!std::strcmp(argv[i], "--device") && i + 1 < argc) index = int32_t(std::atoi(argv[++i]));
  }
  if (seeds.empty()) seeds = {1};
  if (stagings.empty()) stagings = {VkDeviceSize(32) << 20};

  backend::Instance instance;
  backend::InstanceConfig ic;
  other_card(ic);
  ic.application = "bf geometry test";
  ic.validation = validation;
  ic.debug_utils = validation;
  ic.surfaces = false;
  std::string error;
  if (!instance.create(ic, &error)) {
    std::printf("FAIL instance: %s\n", error.c_str());
    return 2;
  }
  for (const bool waits : {false, true}) {  // who waits for the memory of the sparse buffer: the card, or the processor
    Device device;
    backend::DeviceConfig dc;
    dc.index = index;
    dc.bind_wait = waits;
    if (!device.create(instance, dc, &error)) {
      std::printf("FAIL device: %s\n", error.c_str());
      return 2;
    }
    std::printf("device: %s, validation %s\n", device.properties.deviceName,
                instance.validation ? "on" : (validation ? "asked for, not on this PC" : "off"));
    full_size(device);
    lost_memory(device);
    for (VkDeviceSize staging : stagings) {
      for (uint32_t seed : seeds) {
        for (bool sparse : {true, false}) run(device, seed, rounds, staging, sparse);
        for (uint32_t i = 0; i < 60; ++i) run(device, seed * 1000 + i, 6, staging, true);
      }
    }
    device.destroy();
  }
  if (instance.validation) {
    std::printf("validation: %u warnings, %u errors\n", instance.warnings.load(), instance.errors.load());
    expect(instance.errors.load() == 0, "no validation errors");
  }
  instance.destroy();
  std::printf("test_geometry: %llu checks, %d failures\n", (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
