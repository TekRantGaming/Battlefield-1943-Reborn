// The test of the constant buffers on the GPU (task T-0041, item 4): src/constant_buffers.cpp through the backend core.
//
// Each draw has five random buffers, with the sizes the game's draws have (the system constants, 0 to 256 float vectors
// for each stage, the bool and loop words, the fetch words); often a buffer is the same as the draw's before, which is
// then not written again as long as the ring says its piece is held. Now and then a draw is one of earlier draws of the
// batch with some buffers changed (ConstantBuffers::change), as a replay's. The draw binds set 1 with its offsets, in a
// pipeline layout of Pipelines, and draws 1024 points. A vertex shader assembled here reads word i of
// bindings 0, 1, 3 and 4 for vertex i, and a pixel shader word i of binding 2 (the pixel stage's floats are visible
// to the pixel stage only); both store what they read into a storage buffer at set 0, at a place of their own for
// each draw (the draw's instance number). What the GPU read must be what the draw wrote, word for word.
//
// Two batches of draws are in flight at a time, each with its half of the storage buffer, so that the ring is
// written while the GPU still reads its older pieces. A small ring (--ring) makes it wait for them, and makes a
// batch end early when the open pieces fill it.
//
// Usage: test_constant_buffers [--device N] [--seed N] [--rounds N] [--ring BYTES ...]
#include "other_card.h"
#include "../src/constant_buffers.h"
#include "../src/pipelines.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <random>
#include <string>
#include <utility>
#include <vector>

using namespace bf::render;
using namespace bf::render::draw;
using backend::Allocator;
using backend::Device;

namespace {

int g_failures = 0;
uint64_t g_checks = 0;

void expect(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures <= 40) std::printf("FAIL %s\n", what.c_str());
  }
}

constexpr uint32_t kPoints = 1024;    // words read from each buffer: the largest buffer has 1024
constexpr uint32_t kBatch = 48;       // draws a batch
constexpr uint32_t kSlotWords = kConstantsCount * kPoints;  // words of the storage buffer a draw writes

// A small SPIR-V writer: the sections in their order, ids given out as they are asked for.
struct Spirv {
  std::vector<uint32_t> head, annotations, globals, code;
  uint32_t bound = 1;
  uint32_t id() { return bound++; }
  static void op(std::vector<uint32_t>& to, uint32_t opcode, std::initializer_list<uint32_t> args) {
    to.push_back(uint32_t(args.size() + 1) << 16 | opcode);
    to.insert(to.end(), args.begin(), args.end());
  }
  std::vector<uint32_t> words() const {
    std::vector<uint32_t> w = {0x07230203, 0x00010000, 0, bound, 0};
    for (const auto* part : {&head, &annotations, &globals, &code}) w.insert(w.end(), part->begin(), part->end());
    return w;
  }
};

// A shader that stores word i of each of `bindings` (set 1) for invocation i at storage word
// (instance * 5 + binding) * 1024 + i. The vertex shader takes i and the instance from its builtins and passes them
// on; the pixel shader takes them from its flat inputs.
std::vector<uint32_t> reader(bool vertex, std::initializer_list<uint32_t> bindings) {
  Spirv s;
  const uint32_t t_void = s.id(), t_fn = s.id(), t_int = s.id(), t_uint = s.id(), t_float = s.id(), t_uvec4 = s.id(),
                 t_vec4 = s.id(), p_in_int = s.id(), p_out_int = s.id(), p_out_vec4 = s.id(), p_out_float = s.id(),
                 p_uniform_uint = s.id();
  const uint32_t c_int0 = s.id(), c_4 = s.id(), c_5 = s.id(), c_1024 = s.id(), c_f0 = s.id(), c_f1 = s.id(),
                 c_position = s.id();
  const uint32_t in_vertex = s.id(), in_instance = s.id();
  const uint32_t out_position = s.id(), out_size = s.id(), out_vertex = s.id(), out_instance = s.id();
  const uint32_t t_runtime = s.id(), t_storage = s.id(), p_storage = s.id(), storage = s.id();
  const uint32_t main = s.id();

  Spirv::op(s.head, 17, {1});      // OpCapability Shader
  Spirv::op(s.head, 14, {0, 1});   // OpMemoryModel Logical GLSL450
  if (vertex) {
    Spirv::op(s.head, 15, {0, main, 0x6E69616D, 0, in_vertex, in_instance, out_position, out_size, out_vertex,
                           out_instance});
  } else {
    Spirv::op(s.head, 15, {4, main, 0x6E69616D, 0, in_vertex, in_instance});
    Spirv::op(s.head, 16, {main, 7});  // OriginUpperLeft
  }
  if (vertex) {
    Spirv::op(s.annotations, 71, {in_vertex, 11, 42});    // BuiltIn VertexIndex
    Spirv::op(s.annotations, 71, {in_instance, 11, 43});  // BuiltIn InstanceIndex
    Spirv::op(s.annotations, 71, {out_position, 11, 0});  // BuiltIn Position
    Spirv::op(s.annotations, 71, {out_size, 11, 1});      // BuiltIn PointSize
    Spirv::op(s.annotations, 71, {out_vertex, 30, 0});    // Location 0
    Spirv::op(s.annotations, 71, {out_instance, 30, 1});  // Location 1
  } else {
    Spirv::op(s.annotations, 71, {in_vertex, 30, 0});
    Spirv::op(s.annotations, 71, {in_vertex, 14});  // Flat
    Spirv::op(s.annotations, 71, {in_instance, 30, 1});
    Spirv::op(s.annotations, 71, {in_instance, 14});
  }
  Spirv::op(s.annotations, 71, {t_runtime, 6, 4});      // ArrayStride 4
  Spirv::op(s.annotations, 72, {t_storage, 0, 35, 0});  // member 0 Offset 0
  Spirv::op(s.annotations, 71, {t_storage, 3});         // BufferBlock
  Spirv::op(s.annotations, 71, {storage, 34, 0});       // DescriptorSet 0
  Spirv::op(s.annotations, 71, {storage, 33, 0});       // Binding 0

  Spirv::op(s.globals, 19, {t_void});
  Spirv::op(s.globals, 33, {t_fn, t_void});
  Spirv::op(s.globals, 21, {t_int, 32, 1});
  Spirv::op(s.globals, 21, {t_uint, 32, 0});
  Spirv::op(s.globals, 22, {t_float, 32});
  Spirv::op(s.globals, 23, {t_uvec4, t_uint, 4});
  Spirv::op(s.globals, 23, {t_vec4, t_float, 4});
  Spirv::op(s.globals, 43, {t_int, c_int0, 0});
  Spirv::op(s.globals, 43, {t_uint, c_4, 4});
  Spirv::op(s.globals, 43, {t_uint, c_5, kConstantsCount});
  Spirv::op(s.globals, 43, {t_uint, c_1024, kPoints});
  Spirv::op(s.globals, 43, {t_float, c_f0, 0});
  Spirv::op(s.globals, 43, {t_float, c_f1, 0x3F800000});
  Spirv::op(s.globals, 44, {t_vec4, c_position, c_f0, c_f0, c_f0, c_f1});
  Spirv::op(s.globals, 32, {p_in_int, 1, t_int});
  Spirv::op(s.globals, 32, {p_out_int, 3, t_int});
  Spirv::op(s.globals, 32, {p_out_vec4, 3, t_vec4});
  Spirv::op(s.globals, 32, {p_out_float, 3, t_float});
  Spirv::op(s.globals, 32, {p_uniform_uint, 2, t_uint});
  Spirv::op(s.globals, 59, {p_in_int, in_vertex, 1});
  Spirv::op(s.globals, 59, {p_in_int, in_instance, 1});
  if (vertex) {
    Spirv::op(s.globals, 59, {p_out_vec4, out_position, 3});
    Spirv::op(s.globals, 59, {p_out_float, out_size, 3});
    Spirv::op(s.globals, 59, {p_out_int, out_vertex, 3});
    Spirv::op(s.globals, 59, {p_out_int, out_instance, 3});
  }
  Spirv::op(s.globals, 29, {t_runtime, t_uint});
  Spirv::op(s.globals, 30, {t_storage, t_runtime});
  Spirv::op(s.globals, 32, {p_storage, 2, t_storage});
  Spirv::op(s.globals, 59, {p_storage, storage, 2});
  struct Block {
    uint32_t binding, c_binding, c_length, variable;
  };
  std::vector<Block> blocks;
  for (uint32_t binding : bindings) {
    Block b{binding, s.id(), s.id(), s.id()};
    const uint32_t t_array = s.id(), t_struct = s.id(), p_struct = s.id();
    Spirv::op(s.globals, 43, {t_uint, b.c_binding, binding});
    Spirv::op(s.globals, 43, {t_uint, b.c_length, ConstantBuffers::kRange[binding] / 16});
    Spirv::op(s.globals, 28, {t_array, t_uvec4, b.c_length});
    Spirv::op(s.globals, 30, {t_struct, t_array});
    Spirv::op(s.globals, 32, {p_struct, 2, t_struct});
    Spirv::op(s.globals, 59, {p_struct, b.variable, 2});
    Spirv::op(s.annotations, 71, {t_array, 6, 16});      // ArrayStride 16
    Spirv::op(s.annotations, 72, {t_struct, 0, 35, 0});  // member 0 Offset 0
    Spirv::op(s.annotations, 71, {t_struct, 2});         // Block
    Spirv::op(s.annotations, 71, {b.variable, 34, kSetConstants});
    Spirv::op(s.annotations, 71, {b.variable, 33, binding});
    blocks.push_back(b);
  }

  const uint32_t label = s.id(), vi = s.id(), ii = s.id(), v = s.id(), instance = s.id(), vec = s.id(),
                 component = s.id(), slot = s.id();
  Spirv::op(s.code, 54, {t_void, main, 0, t_fn});
  Spirv::op(s.code, 248, {label});
  Spirv::op(s.code, 61, {t_int, vi, in_vertex});
  Spirv::op(s.code, 61, {t_int, ii, in_instance});
  Spirv::op(s.code, 124, {t_uint, v, vi});          // OpBitcast
  Spirv::op(s.code, 124, {t_uint, instance, ii});
  Spirv::op(s.code, 134, {t_uint, vec, v, c_4});    // OpUDiv
  Spirv::op(s.code, 137, {t_uint, component, v, c_4});  // OpUMod
  Spirv::op(s.code, 132, {t_uint, slot, instance, c_5});  // OpIMul
  for (const Block& b : blocks) {
    const uint32_t index = s.id(), from = s.id(), value = s.id(), place = s.id(), words = s.id(), at = s.id(),
                   to = s.id();
    Spirv::op(s.code, 137, {t_uint, index, vec, b.c_length});
    Spirv::op(s.code, 65, {p_uniform_uint, from, b.variable, c_int0, index, component});  // OpAccessChain
    Spirv::op(s.code, 61, {t_uint, value, from});
    Spirv::op(s.code, 128, {t_uint, place, slot, b.c_binding});  // OpIAdd
    Spirv::op(s.code, 132, {t_uint, words, place, c_1024});
    Spirv::op(s.code, 128, {t_uint, at, words, v});
    Spirv::op(s.code, 65, {p_uniform_uint, to, storage, c_int0, at});
    Spirv::op(s.code, 62, {to, value});  // OpStore
  }
  if (vertex) {
    Spirv::op(s.code, 62, {out_position, c_position});
    Spirv::op(s.code, 62, {out_size, c_f1});
    Spirv::op(s.code, 62, {out_vertex, vi});
    Spirv::op(s.code, 62, {out_instance, ii});
  }
  Spirv::op(s.code, 253, {});
  Spirv::op(s.code, 56, {});
  return s.words();
}

struct Gpu {
  Device* device = nullptr;
  VkShaderModule modules[2] = {};
  VkRenderPass pass = VK_NULL_HANDLE;
  VkFramebuffer framebuffer = VK_NULL_HANDLE;
  VkPipeline pipeline = VK_NULL_HANDLE;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  VkDescriptorSet storage_set = VK_NULL_HANDLE;
  const Pipelines::Layout* layout = nullptr;

  bool create(Device& d, Pipelines& pipelines, VkBuffer storage) {
    device = &d;
    const auto& fn = d.fn;
    const std::vector<uint32_t> code[2] = {reader(true, {kConstantsSystem, kConstantsFloatVertex, kConstantsBoolLoop,
                                                         kConstantsFetch}),
                                           reader(false, {kConstantsFloatPixel})};
    for (uint32_t i = 0; i < 2; ++i) {
      VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
      mi.codeSize = code[i].size() * 4;
      mi.pCode = code[i].data();
      if (fn.vkCreateShaderModule(d.handle, &mi, nullptr, &modules[i]) != VK_SUCCESS) return false;
    }
    ShaderInfo vertex_info, pixel_info;
    vertex_info.stage = ShaderStage::kVertex;
    pixel_info.stage = ShaderStage::kPixel;
    layout = pipelines.layout(vertex_info, &pixel_info);
    if (!layout || pipelines.make_layout(*layout) != VK_SUCCESS) return false;
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.maxSets = 1;
    pi.poolSizeCount = 1;
    pi.pPoolSizes = &size;
    if (fn.vkCreateDescriptorPool(d.handle, &pi, nullptr, &pool) != VK_SUCCESS) return false;
    VkDescriptorSetLayout shared = pipelines.shared_memory_layout();
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = pool;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &shared;
    if (fn.vkAllocateDescriptorSets(d.handle, &ai, &storage_set) != VK_SUCCESS) return false;
    VkDescriptorBufferInfo bi{storage, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = storage_set;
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

    VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                                 {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    for (uint32_t i = 0; i < 2; ++i) {
      stages[i].module = modules[i];
      stages[i].pName = "main";
    }
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    VkViewport viewport{0, 0, 1, 1, 0, 1};
    VkRect2D scissor{{0, 0}, {1, 1}};
    VkPipelineViewportStateCreateInfo vs{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vs.viewportCount = vs.scissorCount = 1;
    vs.pViewports = &viewport;
    vs.pScissors = &scissor;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    VkGraphicsPipelineCreateInfo gi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gi.stageCount = 2;
    gi.pStages = stages;
    gi.pVertexInputState = &vi;
    gi.pInputAssemblyState = &ia;
    gi.pViewportState = &vs;
    gi.pRasterizationState = &rs;
    gi.pMultisampleState = &ms;
    gi.pColorBlendState = &cb;
    gi.layout = layout->layout;
    gi.renderPass = pass;
    return fn.vkCreateGraphicsPipelines(d.handle, VK_NULL_HANDLE, 1, &gi, nullptr, &pipeline) == VK_SUCCESS;
  }

  void destroy() {
    if (!device) return;
    const auto& fn = device->fn;
    VkDevice h = device->handle;
    if (pipeline) fn.vkDestroyPipeline(h, pipeline, nullptr);
    if (framebuffer) fn.vkDestroyFramebuffer(h, framebuffer, nullptr);
    if (pass) fn.vkDestroyRenderPass(h, pass, nullptr);
    if (pool) fn.vkDestroyDescriptorPool(h, pool, nullptr);
    for (VkShaderModule m : modules) {
      if (m) fn.vkDestroyShaderModule(h, m, nullptr);
    }
    device = nullptr;
  }
};

// What one draw's buffers hold, for the compare, and what it bound.
struct Written {
  std::vector<uint32_t> words[kConstantsCount];
  ConstantBuffers::Bound bound;
};

struct Batch {
  uint64_t point = 0;
  uint32_t half = 0;
  std::vector<Written> draws;
};

void run(Device& device, Allocator& allocator, Pipelines& pipelines, VkDeviceSize ring_bytes, uint32_t rounds,
         std::mt19937& rng) {
  const auto& fn = device.fn;
  backend::Buffer storage;
  const VkDeviceSize storage_bytes = VkDeviceSize(2) * kBatch * kSlotWords * 4;
  if (!allocator.make_buffer(storage_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, backend::MemoryUse::kReadback,
                             storage) ||
      !storage.data()) {
    expect(false, "the storage buffer");
    return;
  }
  Gpu gpu;
  if (!gpu.create(device, pipelines, storage.handle)) {
    expect(false, "the test pipeline");
    gpu.destroy();
    allocator.destroy(storage);
    return;
  }
  ConstantBuffers ring;
  std::string error;
  if (!ring.create(device, allocator, device.graphics, pipelines.constants_layout(), ring_bytes, &error)) {
    expect(false, "ConstantBuffers::create: " + error);
    gpu.destroy();
    allocator.destroy(storage);
    return;
  }
  backend::CommandPool commands;
  expect(commands.create(device, device.graphics), "command pool");

  auto check = [&](const Batch& batch) {
    if (!device.graphics.wait(batch.point)) {
      expect(false, "the batch's submit");
      return;
    }
    allocator.invalidate(storage.memory);
    const uint32_t* got = reinterpret_cast<const uint32_t*>(storage.data());
    for (uint32_t d = 0; d < batch.draws.size(); ++d) {
      for (uint32_t b = 0; b < kConstantsCount; ++b) {
        const std::vector<uint32_t>& want = batch.draws[d].words[b];
        const uint32_t* at = got + (size_t(batch.half * kBatch + d) * kConstantsCount + b) * kPoints;
        bool same = !std::memcmp(at, want.data(), want.size() * 4);
        expect(same, "draw " + std::to_string(d) + " binding " + std::to_string(b) + ": the GPU read other words");
      }
    }
  };

  // The draw before, so that a buffer can be the same as its.
  SystemConstants system{};
  std::vector<uint32_t> floats[2] = {std::vector<uint32_t>(1024), std::vector<uint32_t>(1024)};
  uint32_t counts[2] = {0, 0};
  uint32_t bool_loop[kBoolLoopWords] = {}, fetch[kFetchWords] = {}, older_fetch[kFetchWords] = {};
  auto randomize = [&](uint32_t* words, size_t n) {
    for (size_t i = 0; i < n; ++i) words[i] = rng();
  };

  Batch batches[2];
  uint64_t draws = 0, early = 0, again = 0, changed_draws = 0, gone = 0;
  uint32_t round = 0, number = 0;
  bool pending = false;  // a draw that found no room, to write again in the next batch
  bool other[kConstantsCount] = {true, true, true, true, true};  // the buffer is not what its last piece holds
  while (round < rounds) {
    Batch& batch = batches[number % 2];
    if (number >= 2) check(batch);
    batch = Batch();
    batch.half = number % 2;
    std::memset(storage.data() + size_t(batch.half) * kBatch * kSlotWords * 4, 0xEE, size_t(kBatch) * kSlotWords * 4);
    allocator.flush(storage.memory);
    VkCommandBuffer cmd = commands.begin();
    VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rb.renderPass = gpu.pass;
    rb.framebuffer = gpu.framebuffer;
    rb.renderArea = {{0, 0}, {1, 1}};
    fn.vkCmdBeginRenderPass(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gpu.pipeline);
    fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gpu.layout->layout, kSetSharedMemory, 1,
                               &gpu.storage_set, 0, nullptr);
    bool kept = false;  // something of an earlier batch is held for this one, so the ring may be full with no draw
    while (batch.draws.size() < kBatch && round < rounds) {
      const Written* earlier = nullptr;
      if (!pending && rng() % 8 == 0) {
        const Batch& from = batches[rng() % 2];
        if (!from.draws.empty()) earlier = &from.draws[rng() % from.draws.size()];
        if (earlier && !ring.keep(earlier->bound)) {
          ++gone;
          earlier = nullptr;
        }
        kept |= earlier != nullptr;
      }
      if (earlier) {
        // An earlier draw of this batch or the one before, with some of its buffers changed.
        Written w = *earlier;
        uint32_t bytes[kConstantsBindings] = {};
        const void* data[kConstantsBindings] = {};
        for (uint32_t b = 0; b < kConstantsCount; ++b) {
          if (w.words[b].empty() || rng() % 2) continue;
          randomize(w.words[b].data(), w.words[b].size());
          bytes[b] = uint32_t(4 * w.words[b].size());
          data[b] = w.words[b].data();
        }
        const ConstantBuffers::Bound from = w.bound;
        if (!ring.change(from, bytes, data, w.bound)) {
          expect(kept, "a change without what it changes");
          ++early;
          break;
        }
        fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gpu.layout->layout, kSetConstants, 1,
                                   &w.bound.set, kConstantsBindings, w.bound.offsets);
        fn.vkCmdDraw(cmd, kPoints, 1, 0, batch.half * kBatch + uint32_t(batch.draws.size()));
        batch.draws.push_back(std::move(w));
        ++changed_draws;
        ++round;
        continue;
      }
      if (!pending) {
        // A new draw: each buffer new, or the same as the draw's before.
        if (rng() % 3) {
          randomize(reinterpret_cast<uint32_t*>(&system), sizeof(system) / 4);
          other[kConstantsSystem] = true;
        }
        for (uint32_t s = 0; s < 2; ++s) {
          if (rng() % 3) {
            other[kConstantsFloatVertex + s] = true;
            const uint32_t pick = rng() % 8;
            counts[s] = pick == 0 ? 0 : pick == 1 ? 256 : pick == 2 ? 1 + rng() % 4 : rng() % 257;
            randomize(floats[s].data(), size_t(4) * counts[s]);
          }
        }
        if (rng() % 4 == 0) {
          randomize(bool_loop, kBoolLoopWords);
          other[kConstantsBoolLoop] = true;
        }
        // The fetch words: new, the same, or the ones of an older draw.
        const uint32_t fetch_pick = rng() % 6;
        other[kConstantsFetch] |= fetch_pick < 4;
        if (fetch_pick == 0) {
          for (uint32_t i = 0; i < kFetchWords; ++i) std::swap(fetch[i], older_fetch[i]);
        } else if (fetch_pick < 4) {
          std::memcpy(older_fetch, fetch, sizeof(fetch));
          randomize(fetch, kFetchWords);
        }
      }
      const void* data[kConstantsCount] = {&system, floats[0].data(), floats[1].data(), bool_loop, fetch};
      const uint32_t sizes[kConstantsCount] = {sizeof(system), 16 * counts[0], 16 * counts[1], sizeof(bool_loop),
                                               sizeof(fetch)};
      uint32_t bytes[kConstantsBindings] = {}, read = 0;
      uint8_t* to[kConstantsBindings] = {};
      for (uint32_t i = 0; i < kConstantsCount; ++i) {
        if (!sizes[i]) continue;
        read |= 1u << i;
        if (other[i] || !ring.held(i)) bytes[i] = sizes[i];
      }
      if (!ring.place(bytes, to)) {
        // The open pieces fill the ring: this batch ends here.
        expect(kept || !batch.draws.empty(), "a place in a ring with nothing open");
        pending = true;
        ++early;
        break;
      }
      pending = false;
      for (uint32_t i = 0; i < kConstantsCount; ++i) {
        again += sizes[i] && !bytes[i];
        if (!bytes[i]) continue;
        std::memcpy(to[i], data[i], bytes[i]);
        other[i] = false;
      }
      ConstantBuffers::Bound bound;
      ring.bind(read, bound);
      fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gpu.layout->layout, kSetConstants, 1,
                                 &bound.set, kConstantsBindings, bound.offsets);
      fn.vkCmdDraw(cmd, kPoints, 1, 0, batch.half * kBatch + uint32_t(batch.draws.size()));
      Written w;
      w.words[kConstantsSystem].assign(reinterpret_cast<const uint32_t*>(&system),
                                       reinterpret_cast<const uint32_t*>(&system) + sizeof(system) / 4);
      w.words[kConstantsFloatVertex].assign(floats[0].begin(), floats[0].begin() + 4 * counts[0]);
      w.words[kConstantsFloatPixel].assign(floats[1].begin(), floats[1].begin() + 4 * counts[1]);
      w.words[kConstantsBoolLoop].assign(bool_loop, bool_loop + kBoolLoopWords);
      w.words[kConstantsFetch].assign(fetch, fetch + kFetchWords);
      w.bound = bound;
      batch.draws.push_back(std::move(w));
      ++draws;
      ++round;
    }
    fn.vkCmdEndRenderPass(cmd);
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                            VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
    batch.point = commands.submit(cmd);
    expect(batch.point != 0, "submit");
    ring.close(batch.point);
    ++number;
  }
  for (uint32_t i = 0; i < 2 && i < number; ++i) check(batches[(number - 1 - i) % 2]);
  const ConstantBuffers::Stats& stats = ring.stats();
  std::printf("ring of %llu bytes: %llu draws and %llu earlier ones changed (%llu were gone) in %u batches (%llu ended "
              "early), %llu bytes written, %llu buffers bound again, %llu waits for the GPU\n",
              (unsigned long long)ring.capacity(), (unsigned long long)draws, (unsigned long long)changed_draws,
              (unsigned long long)gone, number, (unsigned long long)early, (unsigned long long)stats.written_bytes,
              (unsigned long long)again, (unsigned long long)stats.waits);
  expect(stats.draws == draws, "the ring counted every draw");
  uint64_t written = 0;
  for (uint64_t w : stats.written) written += w;
  expect(rounds < 500 || (again > 0 && written > 0 && changed_draws > 0), "buffers written, held and changed");
  device.graphics.wait_idle();
  commands.destroy();
  ring.destroy();
  gpu.destroy();
  allocator.destroy(storage);
}

}  // namespace

int main(int argc, char** argv) {
  int32_t index = -1;
  uint32_t rounds = 2000, seed = 1;
  std::vector<VkDeviceSize> rings;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--device") && i + 1 < argc) index = int32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--rounds") && i + 1 < argc) rounds = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) seed = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--ring") && i + 1 < argc) rings.push_back(VkDeviceSize(std::atoll(argv[++i])));
  }
  if (rings.empty()) rings = {VkDeviceSize(32) << 20, 65536};
  std::mt19937 rng(seed);
  backend::Instance instance;
  backend::InstanceConfig ic;
  other_card(ic);
  ic.application = "bf constant buffers test";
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
  if (!device.features.vertex_pipeline_stores_and_atomics || !device.features.fragment_stores_and_atomics) {
    std::printf("FAIL the device cannot store from the vertex and pixel shaders, which the test needs\n");
    return 2;
  }
  {
    Allocator allocator;
    expect(allocator.create(device), "allocator");
    Pipelines pipelines;
    expect(pipelines.create(device, &error), "pipelines");
    std::printf("device: %s, seed %u, minUniformBufferOffsetAlignment %llu\n", device.properties.deviceName, seed,
                (unsigned long long)device.properties.limits.minUniformBufferOffsetAlignment);
    for (VkDeviceSize bytes : rings) run(device, allocator, pipelines, bytes, rounds, rng);
    pipelines.destroy();
    allocator.destroy();
  }
  device.destroy();
  instance.destroy();
  std::printf("test_constant_buffers: %llu checks, %d failures\n", (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
