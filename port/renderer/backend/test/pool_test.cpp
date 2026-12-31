// The pool of the effects' pipelines (../pool.h) and the recipes in it (../recipe.h), on a driver that is not there:
// it gives out numbers, writes down what it was asked, and stands still or refuses when it is told to.
#include "../backend.h"
#include "../pool.h"
#include "../recipe.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <functional>
#include <initializer_list>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace bf::render::backend;

namespace {

std::atomic<int> g_checks{0}, g_failed{0};
void expect(bool ok, const std::string& what) {
  ++g_checks;
  if (ok) return;
  ++g_failed;
  std::printf("FAIL pool: %s\n", what.c_str());
}

template <typename Handle>
Handle handle_of(uint64_t number) {
  return reinterpret_cast<Handle>(number);
}

// ---- the driver

struct Driver {
  std::mutex lock;
  std::condition_variable change;
  uint64_t next = 0x100;
  std::vector<uint64_t> old_modules;  // given out again, as a driver does
  KnownHandles known;
  std::map<uint64_t, Words> pipelines;  // those there are, each as it was asked for
  std::vector<std::thread::id> makers;  // the thread of each one ever made
  std::multiset<uint64_t> others;       // the samplers, layouts, passes and modules there are
  uint32_t small = 0;                   // samplers, layouts and passes ever made
  uint32_t standing = 0;                // calls that stand still now
  size_t room = ~size_t(0);             // for so many samplers, layouts, passes and modules
  bool stands = false, refuses = false;
  std::vector<uint64_t> named;
  VkPipelineCache cache = VK_NULL_HANDLE;  // of the last pipeline
};
Driver* g_driver = nullptr;

// The call stands still for as long as the driver does.
void stand(std::unique_lock<std::mutex>& hold) {
  ++g_driver->standing;
  g_driver->change.notify_all();
  g_driver->change.wait(hold, [] { return !g_driver->stands; });
  --g_driver->standing;
}

template <typename Info, typename Handle, std::unordered_set<uint64_t> KnownHandles::* Kind>
VkResult VKAPI_CALL make_small(VkDevice, const Info*, const VkAllocationCallbacks*, Handle* out) {
  std::unique_lock<std::mutex> hold(g_driver->lock);
  stand(hold);
  if (g_driver->others.size() >= g_driver->room) return VK_ERROR_TOO_MANY_OBJECTS;
  const uint64_t number = ++g_driver->next;
  (g_driver->known.*Kind).insert(number);
  g_driver->others.insert(number);
  ++g_driver->small;
  *out = handle_of<Handle>(number);
  return VK_SUCCESS;
}
template <typename Handle>
void VKAPI_CALL drop_small(VkDevice, Handle handle, const VkAllocationCallbacks*) {
  if (!handle) return;
  std::lock_guard<std::mutex> hold(g_driver->lock);
  const auto at = g_driver->others.find(handle_number(handle));
  expect(at != g_driver->others.end(), "the driver gets back what it gave, once");
  if (at != g_driver->others.end()) g_driver->others.erase(at);
}
VkResult VKAPI_CALL make_module(VkDevice, const VkShaderModuleCreateInfo* info, const VkAllocationCallbacks*,
                                VkShaderModule* out) {
  std::lock_guard<std::mutex> hold(g_driver->lock);
  uint64_t number = 0;
  if (g_driver->old_modules.empty()) {
    number = ++g_driver->next;
  } else {
    number = g_driver->old_modules.back();
    g_driver->old_modules.pop_back();
  }
  g_driver->known.modules[number] = {program_hash(info->pCode, info->codeSize / 4), nullptr};
  g_driver->others.insert(number);
  *out = handle_of<VkShaderModule>(number);
  return VK_SUCCESS;
}
void VKAPI_CALL drop_module(VkDevice device, VkShaderModule module, const VkAllocationCallbacks* callbacks) {
  drop_small(device, module, callbacks);
  std::lock_guard<std::mutex> hold(g_driver->lock);
  g_driver->known.modules.erase(handle_number(module));
  g_driver->old_modules.push_back(handle_number(module));
}
template <typename Info>
VkResult VKAPI_CALL make_pipelines(VkDevice, VkPipelineCache cache, uint32_t count, const Info* infos,
                                   const VkAllocationCallbacks*, VkPipeline* out) {
  std::unique_lock<std::mutex> hold(g_driver->lock);
  g_driver->cache = cache;
  stand(hold);
  for (uint32_t i = 0; i < count; ++i) {
    out[i] = VK_NULL_HANDLE;
    if (g_driver->refuses) return VK_ERROR_OUT_OF_HOST_MEMORY;
    Words words;
    write_recipe(infos[i], g_driver->known, words);
    const uint64_t number = ++g_driver->next;
    g_driver->pipelines[number] = std::move(words);
    g_driver->makers.push_back(std::this_thread::get_id());
    out[i] = handle_of<VkPipeline>(number);
  }
  return VK_SUCCESS;
}
void VKAPI_CALL drop_pipeline(VkDevice, VkPipeline pipeline, const VkAllocationCallbacks*) {
  if (!pipeline) return;
  std::lock_guard<std::mutex> hold(g_driver->lock);
  expect(g_driver->pipelines.erase(handle_number(pipeline)) == 1, "the driver gets back a pipeline that it gave, once");
}
VkResult VKAPI_CALL name_object(VkDevice, const VkDebugUtilsObjectNameInfoEXT* info) {
  std::lock_guard<std::mutex> hold(g_driver->lock);
  g_driver->named.push_back(info->objectHandle);
  return VK_SUCCESS;
}

Functions functions() {
  Functions fn;
  fn.vkCreateSampler = make_small<VkSamplerCreateInfo, VkSampler, &KnownHandles::samplers>;
  fn.vkCreateDescriptorSetLayout =
      make_small<VkDescriptorSetLayoutCreateInfo, VkDescriptorSetLayout, &KnownHandles::sets>;
  fn.vkCreatePipelineLayout = make_small<VkPipelineLayoutCreateInfo, VkPipelineLayout, &KnownHandles::layouts>;
  fn.vkCreateRenderPass = make_small<VkRenderPassCreateInfo, VkRenderPass, &KnownHandles::passes>;
  fn.vkDestroySampler = drop_small<VkSampler>, fn.vkDestroyDescriptorSetLayout = drop_small<VkDescriptorSetLayout>;
  fn.vkDestroyPipelineLayout = drop_small<VkPipelineLayout>, fn.vkDestroyRenderPass = drop_small<VkRenderPass>;
  fn.vkCreateShaderModule = make_module, fn.vkDestroyShaderModule = drop_module;
  fn.vkCreateGraphicsPipelines = make_pipelines<VkGraphicsPipelineCreateInfo>;
  fn.vkCreateComputePipelines = make_pipelines<VkComputePipelineCreateInfo>;
  fn.vkDestroyPipeline = drop_pipeline;
  fn.vkSetDebugUtilsObjectNameEXT = name_object;
  return fn;
}

// ---- the recipes

constexpr uint64_t kLayout = 0x51, kPass = 0x52, kVertex = 0x53, kFragment = 0x54;

// A graphics pipeline that uses every field there is.
struct Full {
  VkSpecializationMapEntry entries[2] = {{3, 0, 4}, {5, 4, 4}};
  uint32_t numbers[2] = {17, 18};
  VkSpecializationInfo constants{2, entries, 8, numbers};
  VkPipelineShaderStageCreateInfo stages[2]{};
  VkVertexInputBindingDescription binding{2, 24, VK_VERTEX_INPUT_RATE_INSTANCE};
  VkVertexInputAttributeDescription attributes[2] = {{4, 2, VK_FORMAT_R32G32_SFLOAT, 8},
                                                     {6, 2, VK_FORMAT_R8G8B8A8_UNORM, 16}};
  VkPipelineVertexInputStateCreateInfo vertices{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  VkSampleMask mask = 0xF;
  VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  VkPipelineColorBlendAttachmentState targets[2]{};
  VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  VkDynamicState states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  VkFormat formats[2] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R16G16_SFLOAT};
  VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
  VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};

  Full() {
    for (int i = 0; i < 2; ++i) {
      stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
      stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
      stages[i].module = handle_of<VkShaderModule>(i ? kFragment : kVertex);
      stages[i].pName = "main";
    }
    stages[1].pSpecializationInfo = &constants;
    vertices.vertexBindingDescriptionCount = 1, vertices.pVertexBindingDescriptions = &binding;
    vertices.vertexAttributeDescriptionCount = 2, vertices.pVertexAttributeDescriptions = attributes;
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    viewport.viewportCount = viewport.scissorCount = 1;
    raster.cullMode = VK_CULL_MODE_BACK_BIT, raster.lineWidth = 1.0f, raster.depthBiasSlopeFactor = 0.5f;
    samples.rasterizationSamples = VK_SAMPLE_COUNT_4_BIT, samples.pSampleMask = &mask;
    depth.depthTestEnable = VK_TRUE, depth.depthCompareOp = VK_COMPARE_OP_GREATER, depth.maxDepthBounds = 1.0f;
    for (auto& target : targets) target.colorWriteMask = 0xF;
    blend.attachmentCount = 2, blend.pAttachments = targets, blend.blendConstants[2] = 0.25f;
    dynamic.dynamicStateCount = 2, dynamic.pDynamicStates = states;
    rendering.colorAttachmentCount = 2, rendering.pColorAttachmentFormats = formats;
    rendering.depthAttachmentFormat = VK_FORMAT_D32_SFLOAT;
    info.pNext = &rendering;
    info.stageCount = 2, info.pStages = stages;
    info.pVertexInputState = &vertices, info.pInputAssemblyState = &assembly, info.pViewportState = &viewport;
    info.pRasterizationState = &raster, info.pMultisampleState = &samples, info.pDepthStencilState = &depth;
    info.pColorBlendState = &blend, info.pDynamicState = &dynamic;
    info.layout = handle_of<VkPipelineLayout>(kLayout);
  }
};

struct Recipes {
  Driver driver;
  Functions fn = functions();
  KnownHandles known;
  std::vector<Words> seen;  // each different so far

  Recipes() {
    g_driver = &driver;
    known.layouts = {kLayout, kLayout + 0x100};
    known.passes = {kPass};
    known.modules[kVertex] = {1, nullptr}, known.modules[kFragment] = {2, nullptr};
    driver.known = known;
  }
  // What `info` says is written down as nothing before it was, and what is made from the words says the same.
  template <typename Info>
  void check(const Info& info, const std::vector<VkShaderModule>& modules, const std::string& what) {
    Words words;
    expect(write_recipe(info, known, words), what + ": can be written down");
    for (const Words& other : seen) expect(words != other, what + ": the words tell it from every other one");
    seen.push_back(words);
    VkPipeline made = VK_NULL_HANDLE;
    expect(make_recipe(VK_NULL_HANDLE, fn, words, modules, &made) == VK_SUCCESS && made, what + ": made from the words");
    expect(driver.pipelines[handle_number(made)] == words, what + ": the driver was asked for the same");
  }
  template <typename Info>
  void refused(const Info& info, const char* what) {
    Words words;
    expect(!write_recipe(info, known, words), std::string(what) + ": is not written down");
  }
};

// Every word of a structure from `flags` on, one after another, but for the pointers, the counts and the gaps at `not_these`.
template <typename T>
void each_word(T& all, std::initializer_list<size_t> not_these, const std::function<void(const std::string&)>& check) {
  const std::set<size_t> skip(not_these);
  for (size_t at = offsetof(T, flags); at < sizeof(T); at += 4) {
    if (skip.count(at)) continue;
    uint32_t* const word = reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(&all) + at);
    *word ^= 1;
    check("word " + std::to_string(at));
    *word ^= 1;
  }
}
#define BF_AT(type, field) offsetof(type, field), offsetof(type, field) + 4

void test_recipes() {
  Recipes r;
  Full f;
  const std::vector<VkShaderModule> two = {handle_of<VkShaderModule>(kVertex), handle_of<VkShaderModule>(kFragment)};
  auto check = [&](const std::string& what) { r.check(f.info, two, what); };
  auto with = [&](const char* name) {
    return [&, name](const std::string& what) { check(std::string(name) + ", " + what); };
  };
  check("a full one");
  each_word(f.vertices, {offsetof(VkPipelineVertexInputStateCreateInfo, vertexBindingDescriptionCount),
                         BF_AT(VkPipelineVertexInputStateCreateInfo, pVertexBindingDescriptions),
                         offsetof(VkPipelineVertexInputStateCreateInfo, vertexAttributeDescriptionCount),
                         offsetof(VkPipelineVertexInputStateCreateInfo, vertexAttributeDescriptionCount) + 4,
                         BF_AT(VkPipelineVertexInputStateCreateInfo, pVertexAttributeDescriptions)},
            with("the vertices"));
  each_word(f.assembly, {sizeof(f.assembly) - 4}, with("the assembly"));
  each_word(f.viewport, {BF_AT(VkPipelineViewportStateCreateInfo, pViewports),
                         offsetof(VkPipelineViewportStateCreateInfo, scissorCount) + 4,
                         BF_AT(VkPipelineViewportStateCreateInfo, pScissors)},
            with("the viewport"));
  each_word(f.raster, {sizeof(f.raster) - 4}, with("the raster"));
  each_word(f.samples, {BF_AT(VkPipelineMultisampleStateCreateInfo, pSampleMask)}, with("the samples"));
  each_word(f.depth, {}, with("the depth"));
  each_word(f.blend, {offsetof(VkPipelineColorBlendStateCreateInfo, attachmentCount),
                      BF_AT(VkPipelineColorBlendStateCreateInfo, pAttachments)},
            with("the blend"));
  for (size_t at = 0; at < sizeof(f.targets) / 4; ++at) {
    uint32_t* const word = reinterpret_cast<uint32_t*>(f.targets) + at;
    *word ^= 1;
    check("a target's word " + std::to_string(at));
    *word ^= 1;
  }
  const std::pair<const char*, std::function<void(Full&)>> changes[] = {
      {"the flags", [](Full& c) { c.info.flags = VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT; }},
      {"a stage's flags", [](Full& c) { c.stages[0].flags = 1; }},
      {"a stage's kind", [](Full& c) { c.stages[0].stage = VK_SHADER_STAGE_GEOMETRY_BIT; }},
      {"a stage's program", [](Full& c) { c.stages[0].module = c.stages[1].module; }},
      {"no constants", [](Full& c) { c.stages[1].pSpecializationInfo = nullptr; }},
      {"one constant less", [](Full& c) { c.constants.mapEntryCount = 1; }},
      {"a constant's number", [](Full& c) { c.entries[1].constantID = 6; }},
      {"a constant's place", [](Full& c) { c.entries[1].offset = 0; }},
      {"a constant's value", [](Full& c) { c.numbers[1] = 19; }},
      {"a binding's stride", [](Full& c) { c.binding.stride = 28; }},
      {"no binding", [](Full& c) { c.vertices.vertexBindingDescriptionCount = 0; }},
      {"an attribute's format", [](Full& c) { c.attributes[1].format = VK_FORMAT_R8G8B8A8_SNORM; }},
      {"an attribute less", [](Full& c) { c.vertices.vertexAttributeDescriptionCount = 1; }},
      {"the mask", [](Full& c) { c.mask = 7; }},
      {"no mask", [](Full& c) { c.samples.pSampleMask = nullptr; }},
      {"no depth", [](Full& c) { c.info.pDepthStencilState = nullptr; }},
      {"no blend", [](Full& c) { c.info.pColorBlendState = nullptr; }},
      {"a target less", [](Full& c) { c.blend.attachmentCount = 1; }},
      {"nothing dynamic", [](Full& c) { c.info.pDynamicState = nullptr; }},
      {"another dynamic state", [](Full& c) { c.states[1] = VK_DYNAMIC_STATE_LINE_WIDTH; }},
      {"a dynamic state less", [](Full& c) { c.dynamic.dynamicStateCount = 1; }},
      {"the views", [](Full& c) { c.rendering.viewMask = 1; }},
      {"a target's format", [](Full& c) { c.formats[1] = VK_FORMAT_R16G16_UNORM; }},
      {"a format less", [](Full& c) { c.rendering.colorAttachmentCount = 1; }},
      {"the depth's format", [](Full& c) { c.rendering.depthAttachmentFormat = VK_FORMAT_D16_UNORM; }},
      {"a stencil", [](Full& c) { c.rendering.stencilAttachmentFormat = VK_FORMAT_S8_UINT; }},
      {"a render pass", [](Full& c) { c.info.pNext = nullptr, c.info.renderPass = handle_of<VkRenderPass>(kPass); }},
      {"its second part", [](Full& c) {
         c.info.pNext = nullptr, c.info.renderPass = handle_of<VkRenderPass>(kPass), c.info.subpass = 1;
       }},
      {"the layout", [](Full& c) { c.info.layout = handle_of<VkPipelineLayout>(kLayout + 0x100); }},
  };
  for (const auto& [what, change] : changes) {
    Full c;
    change(c);
    r.check(c.info, {c.stages[0].module, c.stages[1].module}, what);
  }
  {
    Full c;
    c.info.stageCount = 1;
    r.check(c.info, {c.stages[0].module}, "one stage");
  }
  VkPipelineTessellationStateCreateInfo patches{VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO};
  VkViewport window{};
  VkPipelineCreationFeedbackCreateInfo feedback{VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO};
  const std::pair<const char*, std::function<void(Full&)>> strange[] = {
      {"an unknown layout", [](Full& c) { c.info.layout = handle_of<VkPipelineLayout>(0x999); }},
      {"an unknown pass", [](Full& c) { c.info.renderPass = handle_of<VkRenderPass>(0x999); }},
      {"an unknown program", [](Full& c) { c.stages[1].module = handle_of<VkShaderModule>(0x999); }},
      {"another entry point", [](Full& c) { c.stages[1].pName = "other"; }},
      {"a pipeline before it", [](Full& c) { c.info.basePipelineHandle = handle_of<VkPipeline>(0x999); }},
      {"patches", [&](Full& c) { c.info.pTessellationState = &patches; }},
      {"a fixed viewport", [&](Full& c) { c.viewport.pViewports = &window; }},
      {"more behind it", [&](Full& c) { c.info.pNext = &feedback; }},
      {"more behind the formats", [&](Full& c) { c.rendering.pNext = &feedback; }},
      {"more behind the raster", [&](Full& c) { c.raster.pNext = &feedback; }},
      {"more behind a stage", [&](Full& c) { c.stages[0].pNext = &feedback; }},
  };
  for (const auto& [what, change] : strange) {
    Full c;
    change(c);
    r.refused(c.info, what);
  }

  VkComputePipelineCreateInfo compute{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  compute.stage = f.stages[1];
  compute.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  compute.layout = f.info.layout;
  r.check(compute, {two[1]}, "a compute pipeline");
  f.numbers[0] = 5;
  r.check(compute, {two[1]}, "with another constant");
  compute.stage.pSpecializationInfo = nullptr;
  r.check(compute, {two[1]}, "with none");
  compute.flags = 1;
  r.check(compute, {two[1]}, "with flags");
  compute.layout = VK_NULL_HANDLE;
  r.refused(compute, "a compute pipeline with an unknown layout");

  // Words that are cut or too long make nothing.
  Words cut = r.seen[0];
  VkPipeline none = VK_NULL_HANDLE;
  cut.pop_back();
  expect(make_recipe(VK_NULL_HANDLE, r.fn, cut, two, &none) != VK_SUCCESS && !none, "cut words make nothing");
  cut = r.seen[0];
  cut.push_back(0);
  expect(make_recipe(VK_NULL_HANDLE, r.fn, cut, two, &none) != VK_SUCCESS && !none, "too many words make nothing");
  expect(make_recipe(VK_NULL_HANDLE, r.fn, {}, two, &none) != VK_SUCCESS && !none, "no words make nothing");
}

// ---- an effect

struct Effect {
  VkSampler sampler = VK_NULL_HANDLE;
  VkDescriptorSetLayout set = VK_NULL_HANDLE;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkRenderPass pass = VK_NULL_HANDLE;
  VkPipeline draw = VK_NULL_HANDLE, compute = VK_NULL_HANDLE;
  VkResult result = VK_SUCCESS;

  // As an effect does it: its modules go as soon as its pipelines are there. `number`: which effect it is.
  void create(VkDevice device, const Functions& fn, uint32_t number = 0) {
    VkSamplerCreateInfo sampled{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    fn.vkCreateSampler(device, &sampled, nullptr, &sampler);
    VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_ALL, &sampler};
    VkDescriptorSetLayoutCreateInfo sets{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    sets.bindingCount = 1, sets.pBindings = &binding;
    fn.vkCreateDescriptorSetLayout(device, &sets, nullptr, &set);
    VkPipelineLayoutCreateInfo layouts{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layouts.setLayoutCount = 1, layouts.pSetLayouts = &set;
    fn.vkCreatePipelineLayout(device, &layouts, nullptr, &layout);
    VkAttachmentDescription target{};
    target.format = VK_FORMAT_R8G8B8A8_UNORM;
    VkSubpassDescription part{};
    VkRenderPassCreateInfo passes{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    passes.attachmentCount = 1, passes.pAttachments = &target, passes.subpassCount = 1, passes.pSubpasses = &part;
    fn.vkCreateRenderPass(device, &passes, nullptr, &pass);
    VkShaderModule modules[2];
    const uint32_t words[2][3] = {{1, 2, number}, {3, 4, number}};
    for (int i = 0; i < 2; ++i) {
      VkShaderModuleCreateInfo code{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
      code.codeSize = sizeof(words[i]), code.pCode = words[i];
      fn.vkCreateShaderModule(device, &code, nullptr, &modules[i]);
    }
    Full f;
    f.stages[0].module = modules[0], f.stages[1].module = modules[1];
    f.info.pNext = nullptr, f.info.renderPass = pass, f.info.layout = layout;
    result = fn.vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &f.info, nullptr, &draw);
    VkComputePipelineCreateInfo c{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    c.stage = f.stages[1], c.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT, c.layout = layout;
    const VkResult second = fn.vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &c, nullptr, &compute);
    if (result == VK_SUCCESS) result = second;
    VkDebugUtilsObjectNameInfoEXT name{VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT};
    name.objectType = VK_OBJECT_TYPE_PIPELINE, name.objectHandle = handle_number(draw), name.pObjectName = "an effect";
    if (draw) fn.vkSetDebugUtilsObjectNameEXT(device, &name);
    for (const VkShaderModule module : modules) fn.vkDestroyShaderModule(device, module, nullptr);
  }
  void destroy(VkDevice device, const Functions& fn) {
    fn.vkDestroyPipeline(device, draw, nullptr), fn.vkDestroyPipeline(device, compute, nullptr);
    fn.vkDestroyRenderPass(device, pass, nullptr), fn.vkDestroyPipelineLayout(device, layout, nullptr);
    fn.vkDestroyDescriptorSetLayout(device, set, nullptr), fn.vkDestroySampler(device, sampler, nullptr);
    *this = {};
  }
  bool operator==(const Effect&) const = default;
};

// A device with a pool, on a new driver. At its end everything is given back.
struct Card {
  Driver driver;
  const VkDevice device = handle_of<VkDevice>(0x2000);
  Functions fn;
  std::unique_ptr<Pool> pool;
  Card() : fn((g_driver = &driver, functions())) { pool = std::make_unique<Pool>(device, fn); }
  ~Card() {
    pool.reset();
    expect(driver.pipelines.empty(), "at the end the driver has every pipeline back");
    expect(driver.others.empty(), "at the end the driver has everything else back");
  }
  void stand(bool on) {
    std::lock_guard<std::mutex> hold(driver.lock);
    driver.stands = on;
    driver.change.notify_all();
  }
  void wait_standing(uint32_t calls = 1) {
    std::unique_lock<std::mutex> hold(driver.lock);
    driver.change.wait(hold, [&] { return driver.standing >= calls; });
  }
  size_t made() {
    std::lock_guard<std::mutex> hold(driver.lock);
    return driver.makers.size();
  }
};

using Turn = Pool::Turn;
bool has_work(const Pool& pool) {
  return pool.has_work(Turn::kFirst) || pool.has_work(Turn::kNext) || pool.has_work(Turn::kBehind);
}
bool work(Pool& pool) { return pool.work(Turn::kFirst) || pool.work(Turn::kNext) || pool.work(Turn::kBehind); }

// Threads as the renderer's workers.
struct Workers {
  Pool& pool;
  std::mutex lock;
  std::condition_variable wake;
  std::atomic<uint32_t> hurried{0}, calmed{0};
  bool ends = false;
  std::vector<std::thread> threads;
  explicit Workers(Pool& of, uint32_t count = 1) : pool(of) {
    pool.set_workers({[this] {
                        { std::lock_guard<std::mutex> hold(lock); }
                        wake.notify_one();
                      },
                      [this](bool on) { ++(on ? hurried : calmed); }});
    for (uint32_t i = 0; i < count; ++i) {
      threads.emplace_back([this] {
        std::unique_lock<std::mutex> hold(lock);
        for (;;) {
          wake.wait(hold, [&] { return ends || has_work(pool); });
          if (ends) return;
          hold.unlock();
          work(pool);
          hold.lock();
        }
      });
    }
  }
  ~Workers() {
    {
      std::lock_guard<std::mutex> hold(lock);
      ends = true;
    }
    wake.notify_all();
    for (std::thread& thread : threads) thread.join();
    pool.end_workers();
  }
};

bool soon(const std::function<bool()>& what) {
  for (int i = 0; i < 5000; ++i) {
    if (what()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return false;
}

void test_without_workers() {
  Card c;
  c.pool->tell(0);
  const auto rehearsal = c.pool->rehearse("test", [] { expect(false, "without workers nothing is rehearsed"); });
  expect(rehearsal->ready() && !has_work(*c.pool) && !work(*c.pool), "without workers a rehearsal is ready at once");
  Effect a, b, other;
  a.create(c.device, c.fn);
  b.create(c.device, c.fn);
  expect(a == b && a.draw && a.compute && a.draw != a.compute, "an effect made twice has the same objects");
  expect(c.driver.small == 4 && c.made() == 2, "the driver made each of them once");
  expect(c.driver.named == std::vector<uint64_t>(2, handle_number(a.draw)), "a pipeline gets its name");
  const Effect before = a;
  a.destroy(c.device, c.fn), b.destroy(c.device, c.fn);
  expect(c.driver.pipelines.size() == 2, "they stay when the effect gives them back");
  a.create(c.device, c.fn);
  expect(a == before && c.made() == 2, "and are there when it is made again");
  other.create(c.device, c.fn, 1);
  expect(other.draw != a.draw && other.compute != a.compute && c.made() == 4, "an effect with other programs has its own");
  expect(other.layout == a.layout && other.pass == a.pass && c.driver.small == 4, "but the same layouts and passes");
  const Pool::Stats s = c.pool->stats();
  expect(s.here == 4 && s.found == 4 && !s.waited && !s.by_workers && s.kept == 4, "the counts say so");
  a.destroy(c.device, c.fn), other.destroy(c.device, c.fn);

  // What cannot be written down is the driver's alone.
  Full f;
  f.info.layout = handle_of<VkPipelineLayout>(0x999);
  VkPipeline strange = VK_NULL_HANDLE, more[2] = {};
  expect(c.fn.vkCreateGraphicsPipelines(c.device, VK_NULL_HANDLE, 1, &f.info, nullptr, &strange) == VK_SUCCESS && strange,
         "a call that cannot be written down goes to the driver");
  const VkGraphicsPipelineCreateInfo pair[2] = {f.info, f.info};
  c.fn.vkCreateGraphicsPipelines(c.device, VK_NULL_HANDLE, 2, pair, nullptr, more);
  expect(more[0] && more[1] && c.pool->stats().here == 6 && c.pool->stats().kept == 4, "so does one for two pipelines");
  for (const VkPipeline one : {strange, more[0], more[1]}) c.fn.vkDestroyPipeline(c.device, one, nullptr);
  c.fn.vkDestroyPipeline(c.device, VK_NULL_HANDLE, nullptr);
  expect(c.driver.pipelines.size() == 4, "and they are given back at once");
}

void test_ahead() {
  Card c;
  Workers w(*c.pool, 2);
  c.pool->tell(0);
  const auto rehearsal = c.pool->rehearse("test", [&] {
    Effect trial;
    trial.create(c.device, c.fn);
    expect(trial.result == VK_SUCCESS && trial.draw && trial.compute, "a rehearsal gets handles");
    trial.destroy(c.device, c.fn);
  });
  expect(soon([&] { return rehearsal->ready(); }), "a rehearsal gets ready");
  expect(c.made() == 2 && !has_work(*c.pool), "the workers made its pipelines");
  for (const std::thread::id& maker : c.driver.makers) expect(maker != std::this_thread::get_id(), "on their threads");
  expect(c.driver.named.empty(), "a stand in gets no name");
  Effect effect;
  effect.create(c.device, c.fn);
  expect(effect.result == VK_SUCCESS && c.made() == 2 && c.driver.pipelines.count(handle_number(effect.draw)) &&
             c.driver.pipelines.count(handle_number(effect.compute)),
         "the effect gets those pipelines");
  effect.destroy(c.device, c.fn);
  const auto again = c.pool->rehearse("test", [&] {
    Effect trial;
    trial.create(c.device, c.fn);
    trial.destroy(c.device, c.fn);
  });
  expect(soon([&] { return again->ready(); }) && c.made() == 2, "a second rehearsal makes nothing");
  const Pool::Stats s = c.pool->stats();
  expect(!s.here && !s.waited && s.found == 2 && s.by_workers == 2 && s.rehearsals == 2, "the counts say so");
}

// The words of what the driver was asked for are the same whether the effect asks itself or a worker does.
void test_same() {
  std::map<uint64_t, Words> asked[2];
  for (int ahead = 0; ahead < 2; ++ahead) {
    Card c;
    Workers w(*c.pool);
    if (ahead) {
      const auto rehearsal = c.pool->rehearse("test", [&] { Effect().create(c.device, c.fn); });
      soon([&] { return rehearsal->ready(); });
    }
    Effect effect;
    effect.create(c.device, c.fn);
    std::lock_guard<std::mutex> hold(c.driver.lock);
    asked[ahead] = {{0, c.driver.pipelines[handle_number(effect.draw)]}, {1, c.driver.pipelines[handle_number(effect.compute)]}};
  }
  expect(!asked[0][0].empty() && asked[0] == asked[1], "a worker asks the driver for what the effect asks for");
}

// Two threads ask for the same sampler while the driver is busy: it makes two, one stays.
void test_same_at_once() {
  Card c;
  c.stand(true);
  VkSampler samplers[2] = {};
  std::vector<std::thread> threads;
  for (VkSampler& sampler : samplers) {
    threads.emplace_back([&] {
      VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
      c.fn.vkCreateSampler(c.device, &info, nullptr, &sampler);
    });
  }
  c.wait_standing(2);
  c.stand(false);
  for (std::thread& thread : threads) thread.join();
  expect(samplers[0] && samplers[0] == samplers[1], "two threads at once get one sampler");
  expect(c.driver.small == 2 && c.driver.others.size() == 1, "and the other one goes back");
}

// A driver allows so many samplers at once.
void test_many_samplers() {
  Card c;
  Effect effect;
  effect.create(c.device, c.fn);  // its set layout names a sampler
  const VkSampler named = effect.sampler;
  effect.destroy(c.device, c.fn);
  const auto make = [&](int number) {
    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.mipLodBias = float(number);
    VkSampler sampler = VK_NULL_HANDLE;
    const VkResult result = c.fn.vkCreateSampler(c.device, &info, nullptr, &sampler);
    expect((result == VK_SUCCESS) == (sampler != VK_NULL_HANDLE), "no sampler without a success");
    return sampler;
  };
  const auto drop = [&](VkSampler sampler) { c.fn.vkDestroySampler(c.device, sampler, nullptr); };
  const VkSampler held = make(1), twice = make(2);
  make(2);
  c.driver.room = c.driver.others.size() + 3;
  for (int number = 3; number < 100; ++number) {
    const VkSampler one = make(number);
    expect(one != VK_NULL_HANDLE, "there is room for another sampler when the others have been given back");
    drop(one);
  }
  drop(twice);
  expect(make(1) == held && make(0) == named, "one that somebody has stays, and so does one that a layout names");
  VkSampler full[3] = {make(100), make(101), make(102)};
  expect(make(2) == twice, "one of two holders is enough");
  expect(!make(103), "when all are in use, the driver's answer is the caller's");
  drop(full[1]);
  expect(make(103) != VK_NULL_HANDLE, "one that is given back makes room");
  expect(!make(101), "and is gone");
}

void test_waiting() {
  Card c;
  Workers w(*c.pool);
  c.pool->tell(0);
  Effect().create(c.device, c.fn, 1);  // so that the small objects are there
  c.stand(true);
  const auto rehearsal = c.pool->rehearse("test", [&] { Effect().create(c.device, c.fn); });
  c.wait_standing();  // the worker has the first one in hand
  expect(!rehearsal->ready(), "a rehearsal is not ready while the driver has one of its pipelines in hand");
  std::thread driver([&] {
    soon([&] { return w.hurried != 0; });
    c.stand(false);
  });
  Effect effect;
  effect.create(c.device, c.fn);
  driver.join();
  expect(effect.result == VK_SUCCESS && c.made() == 4, "whoever needs a pipeline that is being made gets that one");
  expect(w.hurried >= 1 && w.hurried == w.calmed, "the workers are told that somebody waits, and that it is over");
  expect(soon([&] { return rehearsal->ready(); }), "then it is ready");
  const Pool::Stats s = c.pool->stats();
  expect(s.waited >= 1 && s.here + s.by_workers == 4, "the counts say so");
}

// Nobody has begun what the thread that draws needs: it takes it.
void test_taken_and_ended() {
  Card c;
  c.pool->set_workers({[] {}, [](bool) {}});
  c.pool->tell(0);
  auto play = [&](uint32_t number, Turn turn = Turn::kFirst) {
    return c.pool->rehearse("test", [&, number] { Effect().create(c.device, c.fn, number); }, turn);
  };
  const auto first = play(0);
  expect(has_work(*c.pool) && work(*c.pool) && has_work(*c.pool) && !first->ready(), "its two pipelines wait");
  Effect effect;
  effect.create(c.device, c.fn);
  expect(c.made() == 2 && first->ready(), "they are made where they are needed first");
  expect(!work(*c.pool) && !has_work(*c.pool) && c.made() == 2 && c.pool->stats().here == 2, "and nobody makes them again");

  // One that has time goes ahead when somebody needs it sooner.
  const auto calm = play(3, Turn::kBehind), calm_too = play(4, Turn::kBehind);
  expect(!c.pool->has_work(Turn::kFirst) && !c.pool->work(Turn::kFirst) && !c.pool->work(Turn::kNext),
         "what has time is not in the first queues");
  expect(c.pool->work(Turn::kBehind) && c.pool->work(Turn::kBehind) && !calm->ready(), "both rehearsals played");
  const auto next = play(4, Turn::kNext), now = play(4);
  expect(c.pool->work(Turn::kNext) && c.pool->has_work(Turn::kNext), "one plays it for the turn between");
  while (c.pool->work(Turn::kFirst)) {
  }
  expect(next->ready() && !c.pool->work(Turn::kNext) && !c.pool->has_work(Turn::kNext), "which has nothing left then");
  expect(now->ready() && calm_too->ready() && !calm->ready() && c.made() == 4, "what is needed sooner is made first");
  while (c.pool->work(Turn::kBehind)) {
  }
  expect(calm->ready() && !has_work(*c.pool) && c.made() == 6, "and the other one then, each once");

  const auto second = play(1), third = play(2);
  expect(work(*c.pool) && !second->ready() && !third->ready(), "one rehearsal played, one not");
  c.pool->end_workers();
  expect(second->ready() && third->ready() && !has_work(*c.pool) && !work(*c.pool), "without workers nobody waits for them");
  Effect late;
  late.create(c.device, c.fn, 1);
  expect(late.result == VK_SUCCESS && c.made() == 8, "and the effect makes its own");
}

// An effect that goes takes its rehearsal back. And the driver's results of earlier runs come to the workers' calls.
void test_end() {
  Card c;
  std::atomic<int> played{0};
  const auto play = [&](uint32_t number, Turn turn) {
    return c.pool->rehearse("test", [&, number] {
      Effect().create(c.device, c.fn, number);
      ++played;
    }, turn);
  };
  c.pool->set_workers({[] {}, [](bool) {}});
  const auto gone = play(0, Turn::kNext), stays = play(1, Turn::kNext);
  c.pool->end(*gone);
  const VkPipelineCache cache = handle_of<VkPipelineCache>(0x3000);
  while (c.pool->work(Turn::kNext, cache)) {
  }
  expect(played == 1 && !gone->ready() && stays->ready() && c.made() == 2, "one that nobody has begun is never played");
  expect(c.driver.cache == cache, "a worker's pipelines are looked for in the cache that it gives");
  c.pool->end(*stays);
  expect(c.driver.pipelines.size() == 2, "what one asked for stays when it ends");
  c.pool->end_workers();

  Workers w(*c.pool);
  std::atomic<bool> begun{false}, goes_on{false}, ended{false};
  const auto slow = c.pool->rehearse("test", [&] {
    begun = true;
    while (!goes_on) std::this_thread::yield();
    Effect().create(c.device, c.fn, 2);
    ++played;
  });
  expect(soon([&] { return begun.load(); }), "a worker plays it");
  std::thread effect([&] {
    c.pool->end(*slow);
    expect(played == 2, "whoever ends one that is played now waits for it");
    ended = true;
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  expect(!ended && played == 1, "it is still played");
  goes_on = true;
  effect.join();
  expect(soon([&] { return slow->ready(); }) && c.made() == 4, "and what it asked for is made");
}

// The driver takes longer for what it has never seen, and the workers count those.
void test_compiled() {
  Card c;
  c.pool->rehearse("test", [] {});
  Workers w(*c.pool);
  Effect().create(c.device, c.fn, 1);  // so that the small objects are there
  c.stand(true);
  const auto rehearsal = c.pool->rehearse("test", [&] { Effect().create(c.device, c.fn); });
  c.wait_standing();
  std::this_thread::sleep_for(std::chrono::milliseconds(10));
  c.stand(false);
  expect(soon([&] { return rehearsal->ready(); }) && c.pool->stats().compiled >= 1, "a slow one was not in its store");
}

void test_refused() {
  Card c;
  c.pool->set_workers({[] {}, [](bool) {}});
  c.driver.refuses = true;
  const auto rehearsal = c.pool->rehearse("test", [&] { Effect().create(c.device, c.fn); });
  while (work(*c.pool)) {
  }
  expect(rehearsal->ready() && c.pool->stats().failed == 2 && !c.pool->stats().kept, "what the driver refuses holds up nobody");
  Effect effect;
  effect.create(c.device, c.fn);
  expect(effect.result == VK_ERROR_OUT_OF_HOST_MEMORY && !effect.draw, "the effect hears it from the driver");
  c.driver.refuses = false;
  effect.create(c.device, c.fn);
  expect(effect.result == VK_SUCCESS && c.pool->stats().kept == 2, "and may try again");
}

// An effect asks in every frame whether its pipelines are there.
void test_ahead_of_an_effect() {
  Card c;
  Workers w(*c.pool);
  Device with, without;
  with.pool = std::shared_ptr<Pool>(c.pool.get(), [](Pool*) {});
  std::atomic<int> played{0};
  const auto make = [&](uint32_t number) {
    return [&, number] {
      ++played;
      expect(Pool::rehearsing(), "a rehearsal knows that it is one");
      Effect().create(c.device, c.fn, number);
    };
  };
  expect(Ahead().ready(without, "small", make(0)) && !played, "without a pool an effect is ready, and nothing is played");
  Ahead effect;
  c.stand(true);
  expect(!effect.ready(with, "small", make(0)) && !Pool::rehearsing(), "the first question begins the rehearsal");
  c.wait_standing();
  expect(!effect.ready(with, "small", make(0)) && played == 1, "the next ones wait for it");
  c.stand(false);
  expect(soon([&] { return effect.ready(with, "small", make(0)); }) && played == 1 && c.made() == 2, "until it is ready");
  expect(!effect.ready(with, "large", make(1)) || c.made() == 4, "another setting has a rehearsal of its own");
  expect(soon([&] { return effect.ready(with, "large", make(1)); }) && played == 2 && c.made() == 4, "and is ready then");
  expect(soon([&] { return effect.ready(with, "small", make(0)); }) && c.made() == 4, "one that was there makes nothing new");
}

// The log names what the thread that draws made itself.
void test_log() {
  static std::string text;
  set_log([](int, const char* line) { text += std::string(line) + "\n"; });
  const auto says = [](const char* part) { return text.find(part) != std::string::npos; };
  {
    Card c;
    c.pool->tell(1);
    Effect effect;
    effect.create(c.device, c.fn);
    c.pool->named(effect.draw, "fog"), c.pool->named(effect.compute, "wind");
    c.pool->named(handle_of<VkPipeline>(0x999), "nobody's");
    c.pool->tell(2);
    expect(says("frame 2: the thread that draws made 2 pipelines") && says("fog ") && says(", wind "), "the log names them");
    text.clear();
    effect.create(c.device, c.fn);
    c.pool->tell(3);
    expect(text.empty(), "a frame that made none has no line");

    c.pool->set_workers({[] {}, [](bool) {}});
    c.driver.refuses = true;
    c.pool->rehearse("rain", [&] {
      Effect trial;
      trial.create(c.device, c.fn, 1);
      c.pool->named(trial.compute, "drops");
    });
    while (work(*c.pool)) {
    }
    expect(says("could not be made ahead") && says(": rain ") && says(": drops\n"), "and what a worker could not make");
    c.pool->end_workers();
  }
  set_log(nullptr);
}

void test_many_threads() {
  Card c;
  Workers w(*c.pool, 3);
  std::vector<std::thread> threads;
  std::atomic<uint32_t> wrong{0};
  for (uint32_t t = 0; t < 8; ++t) {
    threads.emplace_back([&, t] {
      for (uint32_t i = 0; i < 200; ++i) {
        const uint32_t number = (i * 7 + t) % 40;
        if (t % 2) {
          c.pool->rehearse("test", [&, number] {
            Effect trial;
            trial.create(c.device, c.fn, number);
            trial.destroy(c.device, c.fn);
          }, Turn(i % 3));
        }
        Effect a, b;
        a.create(c.device, c.fn, number);
        b.create(c.device, c.fn, number);
        wrong += !(a == b) || a.result != VK_SUCCESS || !a.draw || !a.compute;
        a.destroy(c.device, c.fn), b.destroy(c.device, c.fn);
      }
    });
  }
  for (std::thread& thread : threads) thread.join();
  expect(!wrong, "eight threads get the same objects for the same content");
  expect(soon([&] { return !has_work(*c.pool); }), "the workers get through");
  expect(c.made() == 80 && c.pool->stats().kept == 80, "each pipeline was made once");
}

}  // namespace

// The checks done; `failed`: those that went wrong.
int test_pool(int& failed) {
  test_recipes();
  test_without_workers();
  test_ahead();
  test_same();
  test_same_at_once();
  test_many_samplers();
  test_waiting();
  test_taken_and_ended();
  test_end();
  test_compiled();
  test_refused();
  test_ahead_of_an_effect();
  test_log();
  for (int i = 0; i < 5; ++i) test_many_threads();
  failed += g_failed;
  return g_checks;
}
