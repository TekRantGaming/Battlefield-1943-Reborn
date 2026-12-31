// The test of sets 2 and 3 of a draw on the GPU (task T-0041, item 4): src/texture_sets.cpp with the bindings, host
// textures and samplers it binds.
//
// A few shader pairs are made here at the start, each with random texture bindings (fetch constant, 2D, 3D or cube,
// signed or not) and sampler bindings (fetch constant, filters) in each stage, and assembled as SPIR-V that reads
// every 2D and 3D texture binding of its stage: two fetches (texels 0 and 1 of row 0, level 0) and three samples at
// explicit LOD 0 through sampler binding i modulo S (u at 0.5, 1.25 and 1.75), stored into a storage buffer at set 0.
// Cube bindings are in the layout and written, but not read.
//
// Each draw takes a random pair and random fetch constants: a 2D or 3D k_8_8_8_8 texture of 2 by 1 texels at a random
// page of random guest memory (often one seen before), a constant with no texture, or the words of the draw before.
// It goes the way a draw goes: TextureBindings::request, update_textures, stage_objects, TextureSets::get for each
// stage, then the draw. Checked:
// - stage_objects against the rules: each view is the binding's texture view (its signed view for a signed binding
//   when it has one) when the texture has the binding's dimension and was loaded, else the placeholder of the
//   dimension; each sampler is the one Samplers gives for the sampler binding's fetch constant, bias and point flag.
// - what the GPU read through the set against a model: the texels T-0042's load gives for the key (unsigned or signed
//   normalized as the view reads them), the white placeholder, and Vulkan's addressing and filtering of a row of 1 or
//   2 texels with the sampler's parameters (choose_sampler).
//
// Odd seeds use pools of 1024 sets, even seeds pools of 3 sets, so that pools fill and are reset while the GPU reads
// the other batch.
//
// Then resolved_textures_case: the guest texture under a resolved one is not loaded while the resolved one is valid, is
// kept through the evictions like every texture a draw requests, and is loaded and sampled once the guest wrote its
// memory.
//
// Usage: test_texture_sets [--device N] [--seed N] [--rounds N]
#include "other_card.h"
#include "../src/pipelines.h"
#include "../src/texture_sets.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <map>
#include <string>
#include <vector>

using namespace bf::render;
using namespace bf::render::draw;
using backend::Allocator;
using backend::Device;
using bf::resources::FetchWords;
using bf::resources::TextureKey;

namespace {

int g_failures = 0;
uint64_t g_checks = 0;

bool expect(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures <= 40) std::printf("FAIL %s\n", what.c_str());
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
  bool coin() { return next() & 1; }
};

constexpr uint32_t kMaxBindings = 6;               // texture bindings of a stage at most
constexpr uint32_t kValues = 5;                    // vec4 values read for each binding
constexpr uint32_t kStageFloats = kMaxBindings * kValues * 4;
constexpr uint32_t kSlotFloats = 2 * kStageFloats;  // what one draw stores
constexpr uint32_t kBatch = 32;                     // draws a batch
constexpr uint32_t kConstants = 8;                  // the fetch constants the draws use
constexpr uint32_t kMemoryBytes = 4u << 20;
constexpr float kU[3] = {0.5f, 1.25f, 1.75f};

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

uint32_t float_bits(float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  return u;
}

// The shader of one stage: reads its 2D and 3D texture bindings as the head of this file says, and stores the values
// at storage float (instance * 2 + stage) * kStageFloats + (binding * 5 + value) * 4 + component.
std::vector<uint32_t> reader(bool vertex, const ShaderInfo& info) {
  Spirv s;
  const uint32_t set = vertex ? kSetTexturesVertex : kSetTexturesPixel;
  const uint32_t t_void = s.id(), t_fn = s.id(), t_int = s.id(), t_uint = s.id(), t_float = s.id(), t_vec4 = s.id(),
                 t_vec3 = s.id(), t_ivec3 = s.id(), p_in_int = s.id(), p_out_int = s.id(), p_out_vec4 = s.id(),
                 p_out_float = s.id(), p_storage_float = s.id();
  const uint32_t t_image[2] = {s.id(), s.id()}, t_sampled[2] = {s.id(), s.id()}, p_image[2] = {s.id(), s.id()};
  const uint32_t t_sampler = s.id(), p_sampler = s.id();
  const uint32_t c_int0 = s.id(), c_int1 = s.id(), c_f0 = s.id(), c_f1 = s.id(), c_half = s.id(),
                 c_position = s.id(), c_fetch[2] = {s.id(), s.id()}, c_slot = s.id(), c_stage = s.id();
  uint32_t c_u[3] = {s.id(), s.id(), s.id()};
  uint32_t c_coord[2][3];
  for (auto& d : c_coord) {
    for (uint32_t& c : d) c = s.id();
  }
  const uint32_t in_instance = s.id(), out_position = s.id(), out_size = s.id(), out_instance = s.id();
  const uint32_t t_runtime = s.id(), t_storage = s.id(), p_storage = s.id(), storage = s.id();
  const uint32_t main = s.id();

  Spirv::op(s.head, 17, {1});     // OpCapability Shader
  Spirv::op(s.head, 14, {0, 1});  // OpMemoryModel Logical GLSL450
  if (vertex) {
    Spirv::op(s.head, 15, {0, main, 0x6E69616D, 0, in_instance, out_position, out_size, out_instance});
  } else {
    Spirv::op(s.head, 15, {4, main, 0x6E69616D, 0, in_instance});
    Spirv::op(s.head, 16, {main, 7});  // OriginUpperLeft
  }
  if (vertex) {
    Spirv::op(s.annotations, 71, {in_instance, 11, 43});  // BuiltIn InstanceIndex
    Spirv::op(s.annotations, 71, {out_position, 11, 0});  // BuiltIn Position
    Spirv::op(s.annotations, 71, {out_size, 11, 1});      // BuiltIn PointSize
    Spirv::op(s.annotations, 71, {out_instance, 30, 0});  // Location 0
  } else {
    Spirv::op(s.annotations, 71, {in_instance, 30, 0});
    Spirv::op(s.annotations, 71, {in_instance, 14});  // Flat
  }
  Spirv::op(s.annotations, 71, {t_runtime, 6, 4});      // ArrayStride 4
  Spirv::op(s.annotations, 72, {t_storage, 0, 35, 0});  // member 0 Offset 0
  Spirv::op(s.annotations, 71, {t_storage, 3});         // BufferBlock
  Spirv::op(s.annotations, 71, {storage, 34, kSetSharedMemory});
  Spirv::op(s.annotations, 71, {storage, 33, 0});

  Spirv::op(s.globals, 19, {t_void});
  Spirv::op(s.globals, 33, {t_fn, t_void});
  Spirv::op(s.globals, 21, {t_int, 32, 1});
  Spirv::op(s.globals, 21, {t_uint, 32, 0});
  Spirv::op(s.globals, 22, {t_float, 32});
  Spirv::op(s.globals, 23, {t_vec4, t_float, 4});
  Spirv::op(s.globals, 23, {t_vec3, t_float, 3});
  Spirv::op(s.globals, 23, {t_ivec3, t_int, 3});
  // OpTypeImage: sampled type, Dim (1 2D, 2 3D), depth, arrayed, multisampled, sampled 1, format unknown.
  Spirv::op(s.globals, 25, {t_image[0], t_float, 1, 0, 1, 0, 1, 0});
  Spirv::op(s.globals, 25, {t_image[1], t_float, 2, 0, 0, 0, 1, 0});
  Spirv::op(s.globals, 26, {t_sampler});
  for (uint32_t d = 0; d < 2; ++d) {
    Spirv::op(s.globals, 27, {t_sampled[d], t_image[d]});
    Spirv::op(s.globals, 32, {p_image[d], 0, t_image[d]});
  }
  Spirv::op(s.globals, 32, {p_sampler, 0, t_sampler});
  Spirv::op(s.globals, 43, {t_int, c_int0, 0});
  Spirv::op(s.globals, 43, {t_int, c_int1, 1});
  Spirv::op(s.globals, 43, {t_float, c_f0, 0});
  Spirv::op(s.globals, 43, {t_float, c_f1, 0x3F800000});
  Spirv::op(s.globals, 43, {t_float, c_half, 0x3F000000});
  for (uint32_t k = 0; k < 3; ++k) Spirv::op(s.globals, 43, {t_float, c_u[k], float_bits(kU[k])});
  Spirv::op(s.globals, 43, {t_uint, c_slot, kSlotFloats});
  Spirv::op(s.globals, 43, {t_uint, c_stage, vertex ? 0 : kStageFloats});
  Spirv::op(s.globals, 44, {t_vec4, c_position, c_f0, c_f0, c_f0, c_f1});
  Spirv::op(s.globals, 44, {t_ivec3, c_fetch[0], c_int0, c_int0, c_int0});
  Spirv::op(s.globals, 44, {t_ivec3, c_fetch[1], c_int1, c_int0, c_int0});
  // The sample coordinates: a 2D array takes the layer as the third coordinate, a 3D image a normalized depth.
  for (uint32_t k = 0; k < 3; ++k) {
    Spirv::op(s.globals, 44, {t_vec3, c_coord[0][k], c_u[k], c_half, c_f0});
    Spirv::op(s.globals, 44, {t_vec3, c_coord[1][k], c_u[k], c_half, c_half});
  }
  Spirv::op(s.globals, 32, {p_in_int, 1, t_int});
  Spirv::op(s.globals, 32, {p_out_int, 3, t_int});
  Spirv::op(s.globals, 32, {p_out_vec4, 3, t_vec4});
  Spirv::op(s.globals, 32, {p_out_float, 3, t_float});
  Spirv::op(s.globals, 32, {p_storage_float, 2, t_float});
  Spirv::op(s.globals, 59, {p_in_int, in_instance, 1});
  if (vertex) {
    Spirv::op(s.globals, 59, {p_out_vec4, out_position, 3});
    Spirv::op(s.globals, 59, {p_out_float, out_size, 3});
    Spirv::op(s.globals, 59, {p_out_int, out_instance, 3});
  }
  Spirv::op(s.globals, 29, {t_runtime, t_float});
  Spirv::op(s.globals, 30, {t_storage, t_runtime});
  Spirv::op(s.globals, 32, {p_storage, 2, t_storage});
  Spirv::op(s.globals, 59, {p_storage, storage, 2});

  // The resources: images at their bindings, samplers after them.
  const uint32_t texture_count = uint32_t(info.textures.size()), sampler_count = uint32_t(info.samplers.size());
  std::vector<uint32_t> images(texture_count, 0), samplers(sampler_count, 0);
  for (uint32_t i = 0; i < texture_count; ++i) {
    const TextureDimension dim = info.textures[i].dimension;
    if (dim == TextureDimension::kCube) continue;
    const uint32_t d = dim == TextureDimension::k3D ? 1 : 0;
    images[i] = s.id();
    Spirv::op(s.globals, 59, {p_image[d], images[i], 0});
    Spirv::op(s.annotations, 71, {images[i], 34, set});
    Spirv::op(s.annotations, 71, {images[i], 33, i});
  }
  for (uint32_t i = 0; i < sampler_count; ++i) {
    samplers[i] = s.id();
    Spirv::op(s.globals, 59, {p_sampler, samplers[i], 0});
    Spirv::op(s.annotations, 71, {samplers[i], 34, set});
    Spirv::op(s.annotations, 71, {samplers[i], 33, texture_count + i});
  }
  std::map<uint32_t, uint32_t> uints;
  auto uint_constant = [&](uint32_t value) {
    auto found = uints.find(value);
    if (found != uints.end()) return found->second;
    const uint32_t c = s.id();
    Spirv::op(s.globals, 43, {t_uint, c, value});
    uints.emplace(value, c);
    return c;
  };

  const uint32_t label = s.id(), ii = s.id(), instance = s.id(), slot = s.id(), base = s.id();
  Spirv::op(s.code, 54, {t_void, main, 0, t_fn});
  Spirv::op(s.code, 248, {label});
  Spirv::op(s.code, 61, {t_int, ii, in_instance});
  Spirv::op(s.code, 124, {t_uint, instance, ii});          // OpBitcast
  Spirv::op(s.code, 132, {t_uint, slot, instance, c_slot});  // OpIMul
  Spirv::op(s.code, 128, {t_uint, base, slot, c_stage});     // OpIAdd
  auto store = [&](uint32_t vec, uint32_t first) {
    for (uint32_t c = 0; c < 4; ++c) {
      const uint32_t value = s.id(), at = s.id(), to = s.id();
      Spirv::op(s.code, 81, {t_float, value, vec, c});  // OpCompositeExtract
      Spirv::op(s.code, 128, {t_uint, at, base, uint_constant(first + c)});
      Spirv::op(s.code, 65, {p_storage_float, to, storage, c_int0, at});  // OpAccessChain
      Spirv::op(s.code, 62, {to, value});                                 // OpStore
    }
  };
  for (uint32_t i = 0; i < texture_count; ++i) {
    if (!images[i]) continue;
    const uint32_t d = info.textures[i].dimension == TextureDimension::k3D ? 1 : 0;
    const uint32_t image = s.id();
    Spirv::op(s.code, 61, {t_image[d], image, images[i]});
    for (uint32_t f = 0; f < 2; ++f) {
      const uint32_t texel = s.id();
      Spirv::op(s.code, 95, {t_vec4, texel, image, c_fetch[f], 2, c_int0});  // OpImageFetch, Lod 0
      store(texel, (i * kValues + f) * 4);
    }
    if (!sampler_count) continue;
    const uint32_t sampler = s.id(), sampled = s.id();
    Spirv::op(s.code, 61, {t_sampler, sampler, samplers[i % sampler_count]});
    Spirv::op(s.code, 86, {t_sampled[d], sampled, image, sampler});  // OpSampledImage
    for (uint32_t k = 0; k < 3; ++k) {
      const uint32_t value = s.id();
      Spirv::op(s.code, 88, {t_vec4, value, sampled, c_coord[d][k], 2, c_f0});  // OpImageSampleExplicitLod, Lod 0
      store(value, (i * kValues + 2 + k) * 4);
    }
  }
  if (vertex) {
    Spirv::op(s.code, 62, {out_position, c_position});
    Spirv::op(s.code, 62, {out_size, c_f1});
    Spirv::op(s.code, 62, {out_instance, ii});
  }
  Spirv::op(s.code, 253, {});
  Spirv::op(s.code, 56, {});
  return s.words();
}

// A random shader pair and its pipeline.
struct Pair {
  ShaderInfo info[2];
  VkShaderModule modules[2] = {};
  VkPipeline pipeline = VK_NULL_HANDLE;
  const Pipelines::Layout* layout = nullptr;
};

ShaderInfo random_stage(Rng& rng, bool vertex) {
  ShaderInfo info;
  info.stage = vertex ? ShaderStage::kVertex : ShaderStage::kPixel;
  const uint32_t textures = rng.below(kMaxBindings + 1);
  for (uint32_t i = 0; i < textures; ++i) {
    draw::TextureBinding t;
    t.binding = i;
    t.fetch_constant = rng.below(kConstants);
    const uint32_t pick = rng.below(10);
    t.dimension = pick < 6 ? TextureDimension::k2D : pick < 9 ? TextureDimension::k3D : TextureDimension::kCube;
    t.is_signed = rng.below(3) == 0;
    info.textures.push_back(t);
  }
  const uint32_t samplers = textures ? 1 + rng.below(3) : rng.below(2);
  for (uint32_t i = 0; i < samplers; ++i) {
    SamplerBinding b;
    b.binding = textures + i;
    b.fetch_constant = rng.below(kConstants);
    b.mag_filter = uint8_t(rng.below(4));
    b.min_filter = uint8_t(rng.below(4));
    b.mip_filter = uint8_t(rng.below(4));
    const uint32_t aniso = rng.below(6);
    b.aniso_filter = uint8_t(aniso < 3 ? 0 : aniso < 5 ? 7 : 1 + rng.below(5));
    info.samplers.push_back(b);
  }
  return info;
}

struct Gpu {
  Device* device = nullptr;
  VkRenderPass pass = VK_NULL_HANDLE;
  VkFramebuffer framebuffer = VK_NULL_HANDLE;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  VkDescriptorSet storage_set = VK_NULL_HANDLE;
  std::vector<Pair> pairs;

  bool create(Device& d, Pipelines& pipelines, VkBuffer storage, Rng& rng, uint32_t count) {
    device = &d;
    const auto& fn = d.fn;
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

    pairs.resize(count);
    for (Pair& p : pairs) {
      p.info[0] = random_stage(rng, true);
      p.info[1] = random_stage(rng, false);
      for (uint32_t i = 0; i < 2; ++i) {
        const std::vector<uint32_t> code = reader(i == 0, p.info[i]);
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        mi.codeSize = code.size() * 4;
        mi.pCode = code.data();
        if (fn.vkCreateShaderModule(d.handle, &mi, nullptr, &p.modules[i]) != VK_SUCCESS) return false;
      }
      p.layout = pipelines.layout(p.info[0], &p.info[1]);
      if (!p.layout || pipelines.make_layout(*p.layout) != VK_SUCCESS) return false;
      VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                                   {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
      stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
      stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
      for (uint32_t i = 0; i < 2; ++i) {
        stages[i].module = p.modules[i];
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
      gi.layout = p.layout->layout;
      gi.renderPass = pass;
      if (fn.vkCreateGraphicsPipelines(d.handle, VK_NULL_HANDLE, 1, &gi, nullptr, &p.pipeline) != VK_SUCCESS) {
        return false;
      }
    }
    return true;
  }

  void destroy() {
    if (!device) return;
    const auto& fn = device->fn;
    VkDevice h = device->handle;
    for (Pair& p : pairs) {
      if (p.pipeline) fn.vkDestroyPipeline(h, p.pipeline, nullptr);
      for (VkShaderModule m : p.modules) {
        if (m) fn.vkDestroyShaderModule(h, m, nullptr);
      }
    }
    pairs.clear();
    if (framebuffer) fn.vkDestroyFramebuffer(h, framebuffer, nullptr);
    if (pass) fn.vkDestroyRenderPass(h, pass, nullptr);
    if (pool) fn.vkDestroyDescriptorPool(h, pool, nullptr);
    device = nullptr;
  }
};

// The fetch words of a 2 by 1 k_8_8_8_8 texture (2D or 3D) with random signs, clamps, swizzle, filters, endian and
// border, at a page of the guest memory; or of a constant with no texture.
FetchWords random_fetch(Rng& rng) {
  FetchWords w{};
  const bool texture = rng.below(6) != 0;
  const bool three_d = rng.below(4) == 0;
  const uint32_t clamps = uint32_t(rng.next()) & 0x1FF;
  w.dword[0] = (texture ? 2u : 0u) | (rng.below(256) << 2) | (clamps << 10) | (1u << 22);
  // One texture in 16 lies past the end of the guest memory: its load fails and it is never loaded.
  const uint32_t pages = kMemoryBytes / 4096;
  const uint32_t page = rng.below(16) == 0 ? pages + 1 + rng.below(64) : 1 + rng.below(pages - 2);
  w.dword[1] = 6u | (rng.below(4) << 6) | (page << 12);
  w.dword[2] = 1;  // width 2, height 1 (and depth 1), in the fields of either dimension
  w.dword[3] = (rng.below(4096) << 1) | (rng.below(512) << 19);
  w.dword[4] = 0;
  w.dword[5] = rng.below(4) | ((three_d ? 2u : 1u) << 9);
  return w;
}

// What a texel reads as through a view of `format`.
void texel_value(const uint8_t* bytes, bool snorm, float out[4]) {
  for (uint32_t c = 0; c < 4; ++c) {
    if (snorm) {
      const float v = float(int8_t(bytes[c])) / 127.0f;
      out[c] = v < -1.0f ? -1.0f : v;
    } else {
      out[c] = float(bytes[c]) / 255.0f;
    }
  }
}

// Vulkan's wrap of a texel index for a row of `n` texels; -1 for the border.
int32_t wrap(int32_t i, int32_t n, VkSamplerAddressMode mode) {
  switch (mode) {
    case VK_SAMPLER_ADDRESS_MODE_REPEAT:
      return ((i % n) + n) % n;
    case VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT: {
      int32_t t = ((i % (2 * n)) + 2 * n) % (2 * n);
      return t >= n ? 2 * n - 1 - t : t;
    }
    case VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE:
      return i < 0 ? 0 : i >= n ? n - 1 : i;
    default:  // clamp to border
      return i < 0 || i >= n ? -1 : i;
  }
}

// A sample at (u, centre) of a row of `n` texels at LOD 0 with the sampler's parameters.
void sample(const float texels[2][4], int32_t n, float u, const SamplerParameters& p, float out[4]) {
  const float border = p.border_color == VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE ? 1.0f : 0.0f;
  float lod = p.mip_lod_bias;
  lod = lod < p.min_lod ? p.min_lod : lod > p.max_lod ? p.max_lod : lod;
  const VkFilter filter = lod <= 0.0f ? p.mag_filter : p.min_filter;
  auto at = [&](int32_t i, uint32_t c) {
    const int32_t k = wrap(i, n, p.address_u);
    return k < 0 ? border : texels[k][c];
  };
  for (uint32_t c = 0; c < 4; ++c) {
    if (filter == VK_FILTER_NEAREST) {
      out[c] = at(int32_t(std::floor(u * float(n))), c);
    } else {
      const float x = u * float(n) - 0.5f;
      const int32_t i0 = int32_t(std::floor(x));
      const float a = x - float(i0);
      out[c] = (1.0f - a) * at(i0, c) + a * at(i0 + 1, c);
    }
  }
}

// What one draw should store, and which floats to compare.
struct Expected {
  std::vector<float> values = std::vector<float>(kSlotFloats, 0.0f);
  std::vector<uint8_t> checked = std::vector<uint8_t>(kSlotFloats, 0);
  std::string what;
};

struct Batch {
  uint64_t point = 0;
  uint32_t half = 0;
  std::vector<Expected> draws;
};

void run(Device& device, Allocator& allocator, Pipelines& pipelines, uint32_t seed, uint32_t rounds) {
  Rng rng(seed);
  const auto& fn = device.fn;
  std::string error;
  backend::Buffer storage;
  const VkDeviceSize storage_bytes = VkDeviceSize(2) * kBatch * kSlotFloats * 4;
  if (!expect(allocator.make_buffer(storage_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, backend::MemoryUse::kReadback,
                                    storage) && storage.data(),
              "the storage buffer")) {
    return;
  }
  Gpu gpu;
  HostTextures textures;
  Samplers samplers;
  TextureSets sets;
  backend::CommandPool commands;
  TextureBindings bindings;
  const uint32_t sets_per_pool = seed % 2 ? 1024 : 3;
  bool ok = expect(gpu.create(device, pipelines, storage.handle, rng, 8), "the test pipelines") &&
            expect(textures.create(device, allocator, device.graphics, HostTexturesConfig(), &error),
                   "HostTextures::create: " + error) &&
            expect(samplers.create(device, &error), "Samplers::create: " + error) &&
            expect(sets.create(device, device.graphics, &error, sets_per_pool), "TextureSets::create: " + error) &&
            expect(commands.create(device, device.graphics), "command pool");
  if (!ok) {
    device.graphics.wait_idle();
    commands.destroy();
    sets.destroy();
    samplers.destroy();
    textures.destroy();
    gpu.destroy();
    allocator.destroy(storage);
    return;
  }
  bindings.init(&textures, device.features.texture_compression_bc);
  TextureViews views;  // no resolved textures here: every view is a guest texture or a placeholder
  views.init(&bindings, nullptr);

  std::vector<uint8_t> memory(kMemoryBytes);
  for (size_t i = 0; i < memory.size(); i += 8) {
    const uint64_t v = rng.next();
    std::memcpy(&memory[i], &v, 8);
  }
  const bf::resources::PhysicalMemory physical{memory.data(), memory.size()};
  bf::resources::DirtyRanges dirty;

  uint32_t fetch[32][6] = {};
  std::vector<FetchWords> seen;
  for (uint32_t c = 0; c < kConstants; ++c) {
    const FetchWords w = random_fetch(rng);
    std::memcpy(fetch[c], w.dword, sizeof(fetch[c]));
  }

  auto check = [&](const Batch& batch) {
    if (!expect(device.graphics.wait(batch.point), "the batch's submit")) return;
    allocator.invalidate(storage.memory);
    const float* got = reinterpret_cast<const float*>(storage.data()) + size_t(batch.half) * kBatch * kSlotFloats;
    for (size_t d = 0; d < batch.draws.size(); ++d) {
      const Expected& e = batch.draws[d];
      for (uint32_t i = 0; i < kSlotFloats; ++i) {
        if (!e.checked[i]) continue;
        const float g = got[d * kSlotFloats + i];
        if (!expect(std::fabs(g - e.values[i]) <= 0.006f,
                    e.what + ": float " + std::to_string(i) + " read " + std::to_string(g) + ", the model gives " +
                        std::to_string(e.values[i]))) {
          break;
        }
      }
    }
  };

  Batch batches[2];
  uint64_t draws = 0, guest_views = 0, signed_views = 0, placeholders = 0, other_dimension = 0, unloaded = 0;
  uint32_t number = 0, round = 0;
  while (round < rounds) {
    Batch& batch = batches[number % 2];
    if (number >= 2) check(batch);
    batch = Batch();
    batch.half = number % 2;
    std::memset(storage.data() + size_t(batch.half) * kBatch * kSlotFloats * 4, 0xEE,
                size_t(kBatch) * kSlotFloats * 4);
    allocator.flush(storage.memory);
    const uint64_t frame = number + 1;
    VkCommandBuffer cmd = commands.begin();
    while (batch.draws.size() < kBatch && round < rounds) {
      ++round;
      // New words for some constants: a new texture, one seen before, or the words kept.
      for (uint32_t c = 0; c < kConstants; ++c) {
        const uint32_t pick = rng.below(8);
        if (pick < 2) {
          const FetchWords w = random_fetch(rng);
          seen.push_back(w);
          std::memcpy(fetch[c], w.dword, sizeof(fetch[c]));
        } else if (pick < 4 && !seen.empty()) {
          std::memcpy(fetch[c], seen[rng.below(uint32_t(seen.size()))].dword, sizeof(fetch[c]));
        }
      }
      const Pair& pair = gpu.pairs[rng.below(uint32_t(gpu.pairs.size()))];
      const float bias_choices[4] = {0.0f, -0.5f, 0.5f, 1.0f};
      const float lod_bias = bias_choices[rng.below(4)];
      const uint32_t packed_mask = rng.below(4) == 0 ? uint32_t(rng.next()) & 0xFF : 0;
      const uint32_t used = used_texture_mask(pair.info[0], &pair.info[1]);
      uint32_t want_used = 0;
      for (const ShaderInfo& info : pair.info) {
        for (const auto& t : info.textures) want_used |= 1u << t.fetch_constant;
      }
      expect(used == want_used, "used_texture_mask");
      bindings.request(used, fetch);
      update_textures(cmd, views, textures, used, fetch, dirty, physical);

      Expected e;
      e.what = "seed " + std::to_string(seed) + " draw " + std::to_string(draws);
      StageObjects objects[2];
      VkDescriptorSet stage_sets[2] = {};
      bool drawable = true;
      for (uint32_t stage = 0; stage < 2; ++stage) {
        const ShaderInfo& info = pair.info[stage];
        if (!expect(stage_objects(info, views, samplers, fetch, lod_bias, packed_mask, frame, objects[stage]),
                    e.what + ": stage_objects")) {
          drawable = false;
          continue;
        }
        const StageObjects& o = objects[stage];
        expect(o.views.size() == info.textures.size() && o.samplers.size() == info.samplers.size() &&
                   o.kinds.size() == info.textures.size(),
               e.what + ": the counts of stage_objects");
        // The samplers: the ones Samplers gives for each binding.
        std::vector<SamplerParameters> parameters;
        for (size_t j = 0; j < info.samplers.size() && j < o.samplers.size(); ++j) {
          const SamplerBinding& sb = info.samplers[j];
          const bool point = (packed_mask >> sb.fetch_constant) & 1;
          expect(o.samplers[j] == samplers.get(fetch[sb.fetch_constant], sb, lod_bias, point),
                 e.what + ": sampler " + std::to_string(j));
          const SamplerChoice choice =
              choose_sampler(fetch[sb.fetch_constant], sb, lod_bias, point, samplers.anisotropic_override,
                             samplers.limits());
          parameters.push_back(choice.parameters);
        }
        // The views, and the values the GPU reads through them.
        for (size_t i = 0; i < info.textures.size() && i < o.views.size(); ++i) {
          const draw::TextureBinding& tb = info.textures[i];
          const ViewDimension dimension = view_dimension(tb.dimension);
          const FetchBinding* binding = bindings.valid(tb.fetch_constant);
          HostTexture* texture = binding ? binding->texture : nullptr;
          VkImageView want = textures.placeholder(dimension);
          ViewKind want_kind = ViewKind::kPlaceholder;
          bool snorm = false;
          if (texture && texture->desc.dimension != dimension) {
            want_kind = ViewKind::kOtherDimension;
            ++other_dimension;
          } else if (texture && !texture->loaded) {
            ++unloaded;
          } else if (texture) {
            want_kind = ViewKind::kGuest;
            snorm = tb.is_signed && texture->signed_view;
            want = snorm ? texture->signed_view : texture->view;
          }
          if (want_kind != ViewKind::kGuest) {
            ++placeholders;
          } else if (snorm) {
            ++signed_views;
          } else {
            ++guest_views;
          }
          expect(o.views[i] == want && o.kinds[i] == want_kind,
                 e.what + ": the view of stage " + std::to_string(stage) + " binding " + std::to_string(i));
          if (tb.dimension == TextureDimension::kCube) continue;
          float texels[2][4];
          int32_t n = 1;
          if (want_kind == ViewKind::kGuest) {
            const bf::resources::LoadResult load = bf::resources::load_texture(texture->key, physical, true, false);
            if (!expect(load.ok && !load.levels.empty() && load.levels[0].row_bytes >= 8, e.what + ": the load")) {
              continue;
            }
            texel_value(load.levels[0].data.data(), snorm, texels[0]);
            texel_value(load.levels[0].data.data() + 4, snorm, texels[1]);
            n = 2;
          } else {
            for (auto& t : texels) {
              for (float& v : t) v = 1.0f;
            }
          }
          const uint32_t first = stage * kStageFloats + uint32_t(i) * kValues * 4;
          for (uint32_t f = 0; f < uint32_t(n); ++f) {
            for (uint32_t c = 0; c < 4; ++c) {
              e.values[first + f * 4 + c] = texels[f][c];
              e.checked[first + f * 4 + c] = 1;
            }
          }
          if (parameters.empty()) continue;
          const SamplerParameters& p = parameters[i % parameters.size()];
          for (uint32_t k = 0; k < 3; ++k) {
            float value[4];
            sample(texels, n, kU[k], p, value);
            for (uint32_t c = 0; c < 4; ++c) {
              e.values[first + (2 + k) * 4 + c] = value[c];
              e.checked[first + (2 + k) * 4 + c] = 1;
            }
          }
        }
        stage_sets[stage] = sets.get(pair.layout->sets[stage == 0 ? kSetTexturesVertex : kSetTexturesPixel], o);
        if (!expect(stage_sets[stage] != VK_NULL_HANDLE, e.what + ": TextureSets::get")) drawable = false;
      }
      if (!drawable) continue;
      VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
      rb.renderPass = gpu.pass;
      rb.framebuffer = gpu.framebuffer;
      rb.renderArea = {{0, 0}, {1, 1}};
      fn.vkCmdBeginRenderPass(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
      fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pair.pipeline);
      fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pair.layout->layout, kSetSharedMemory, 1,
                                 &gpu.storage_set, 0, nullptr);
      fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pair.layout->layout, kSetTexturesVertex, 2,
                                 stage_sets, 0, nullptr);
      fn.vkCmdDraw(cmd, 1, 1, 0, batch.half * kBatch + uint32_t(batch.draws.size()));
      fn.vkCmdEndRenderPass(cmd);
      batch.draws.push_back(std::move(e));
      ++draws;
    }
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                            VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
    batch.point = commands.submit(cmd);
    expect(batch.point != 0, "submit");
    textures.submitted(batch.point);
    sets.close(batch.point);
    ++number;
  }
  for (uint32_t i = 0; i < 2 && i < number; ++i) check(batches[(number - 1 - i) % 2]);
  const TextureSets::Stats& stats = sets.stats();
  std::printf("seed %u, pools of %u sets: %llu draws, views: %llu guest, %llu signed, %llu placeholders (%llu of "
              "another dimension, %llu never loaded); %llu textures, %zu samplers; sets: %llu asked, %llu written, "
              "%llu given again, %llu pools made, %llu resets\n",
              seed, sets_per_pool, (unsigned long long)draws, (unsigned long long)guest_views,
              (unsigned long long)signed_views, (unsigned long long)placeholders,
              (unsigned long long)other_dimension, (unsigned long long)unloaded,
              (unsigned long long)textures.stats().made, samplers.count(), (unsigned long long)stats.gets,
              (unsigned long long)stats.written, (unsigned long long)stats.reused, (unsigned long long)stats.pools,
              (unsigned long long)stats.resets);
  expect(stats.written + stats.reused == stats.gets, "every set asked for is written or given again");
  expect(stats.reused > 0, "some sets are given again");
  expect(sets_per_pool > 8 || stats.resets > 0, "small pools are reset and used again");
  expect(guest_views > 0 && signed_views > 0 && placeholders > 0 && other_dimension > 0 && unloaded > 0,
         "every kind of view is met");
  device.graphics.wait_idle();
  commands.destroy();
  sets.destroy();
  samplers.destroy();
  textures.destroy();
  gpu.destroy();
  allocator.destroy(storage);
}

// A fetch whose memory a resolve filled, next to one of plain guest data, for many frames.
void resolved_textures_case(Device& device, Allocator& allocator) {
  constexpr uint32_t kSize = 1u << 20, kFrames = 40, kKeep = 5;
  std::vector<uint8_t> memory(kSize);
  for (size_t i = 0; i < memory.size(); ++i) memory[i] = uint8_t(i * 7 + (i >> 9));
  const bf::resources::PhysicalMemory physical{memory.data(), memory.size()};
  bf::resources::DirtyRanges dirty;
  std::string error;
  HostTextures textures;
  backend::CommandPool commands;
  ResolvedTextures resolved;
  if (!expect(textures.create(device, allocator, device.graphics, HostTexturesConfig(), &error),
              "HostTextures::create: " + error) ||
      !expect(commands.create(device, device.graphics), "command pool")) {
    commands.destroy();
    textures.destroy();
    return;
  }
  resolved.create(&device, &allocator, RenderScale{1, 1});
  resolved.watch(memory.data(), memory.size(), [](uint32_t, uint32_t) { return true; });
  TextureBindings bindings;
  bindings.init(&textures, device.features.texture_compression_bc);
  TextureViews views;
  views.init(&bindings, &resolved);

  // Constants 0 and 1: 64 by 64 texels of k_8_8_8_8. A resolve wrote the memory of the first.
  constexpr uint32_t kWidth = 64, kAddress[2] = {0x10000, 0x40000}, kUsed = 3;
  uint32_t fetch[32][6] = {};
  for (uint32_t c = 0; c < 2; ++c) {
    fetch[c][0] = 2u | ((kWidth >> 5) << 22);
    fetch[c][1] = 6u | kAddress[c];
    fetch[c][2] = (kWidth - 1) | ((kWidth - 1) << 13);
    fetch[c][3] = 0x688u << 1;
    fetch[c][5] = 1u << 9;
  }
  auto resolve = [&] {
    ResolvedTexture* t = resolved.get_or_create(kAddress[0], 6, kWidth, kWidth, 1);
    if (expect(t && t->made, "the resolved texture")) resolved.touch(t, kWidth * kWidth * 4);
    return t;
  };
  ResolvedTexture* target = resolve();
  auto draw = [&](uint64_t frame) {
    bindings.request(kUsed, fetch);
    bindings.mark_used(kUsed, frame);
    if (!textures_need_update(views, kUsed, fetch, dirty)) return;
    VkCommandBuffer cmd = commands.begin();
    expect(update_textures(cmd, views, textures, kUsed, fetch, dirty, physical) == 0, "the loads of a draw");
    expect(!textures_need_update(views, kUsed, fetch, dirty), "nothing is left to load after update_textures");
    textures.submitted(commands.submit(cmd));
  };
  auto kind = [&](uint32_t c, uint64_t frame, VkImageView* view = nullptr) {
    ViewKind k = ViewKind::kPlaceholder;
    const VkImageView v = views.view(c, fetch[c], ViewDimension::k2DArray, false, frame, &k);
    if (view) *view = v;
    return k;
  };
  uint64_t frame = 1;
  uint32_t evicted = 0;
  for (; frame <= kFrames; ++frame) {
    draw(frame);
    VkImageView view = VK_NULL_HANDLE;
    expect(kind(0, frame, &view) == ViewKind::kResolved && target && view == target->array_view,
           "the resolved texture is sampled");
    expect(kind(1, frame) == ViewKind::kGuest, "the other one is a guest texture");
    if (const uint32_t n = textures.evict(frame, kKeep)) {
      evicted += n;
      bindings.reset();  // as the session does: the bindings hold pointers to them
    }
  }
  expect(textures.stats().loads == 1, "one load in all, of the texture that is sampled: " +
                                          std::to_string(textures.stats().loads));
  expect(textures.stats().made == 2 && evicted == 0,
         "both textures are made once and kept while draws request them: " + std::to_string(textures.stats().made) +
             " made, " + std::to_string(evicted) + " destroyed");
  // The guest writes its memory: the resolved texture is out of date, and the guest's data is loaded and sampled.
  resolved.note_range(kAddress[0], 4096, true);
  dirty.announce(kAddress[0], 4096, bf::resources::Source::kTextureUnlock);
  draw(frame);
  expect(kind(0, frame) == ViewKind::kGuest, "the guest's own data is sampled after a write");
  expect(textures.stats().loads == 2, "its texture is loaded then");
  // A cube binding reads no texture resolved as a plain one, so it does not count as one that does.
  resolve();
  expect(views.takes_resolve(fetch[0], ViewDimension::k2DArray) &&
             !views.takes_resolve(fetch[0], ViewDimension::kCube) &&
             !views.takes_resolve(fetch[0], ViewDimension::k3D) &&
             !views.takes_resolve(fetch[1], ViewDimension::k2DArray),
         "takes_resolve");
  // Not requested any more: both go.
  evicted = textures.evict(frame + kKeep + 1, kKeep);
  expect(evicted == 2, "textures no draw requests are destroyed: " + std::to_string(evicted));
  bindings.reset();
  device.graphics.wait_idle();
  resolved.destroy();
  commands.destroy();
  textures.destroy();
}

}  // namespace

int main(int argc, char** argv) {
  int32_t index = -1;
  uint32_t rounds = 2000, seed = 1;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--device") && i + 1 < argc) index = int32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--rounds") && i + 1 < argc) rounds = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) seed = uint32_t(std::atoi(argv[++i]));
  }
  backend::Instance instance;
  backend::InstanceConfig ic;
  other_card(ic);
  ic.application = "bf texture sets test";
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
    std::printf("device: %s\n", device.properties.deviceName);
    run(device, allocator, pipelines, seed, rounds);
    resolved_textures_case(device, allocator);
    pipelines.destroy();
    allocator.destroy();
  }
  device.destroy();
  instance.destroy();
  std::printf("test_texture_sets: %llu checks, %d failures\n", (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
