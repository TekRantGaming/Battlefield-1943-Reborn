#include "recipe.h"

#include <cstring>
#include <deque>

namespace bf::render::backend {
namespace {

constexpr uint32_t kGraphics = 1, kCompute = 2;

// Fields of a Vulkan structure that stand one behind the other, four bytes each: from `first` to `last`, both with it.
template <typename First, typename Last>
size_t field_words(const First& first, const Last& last) {
  return (size_t(reinterpret_cast<const uint8_t*>(&last) - reinterpret_cast<const uint8_t*>(&first)) + sizeof(last)) / 4;
}

class Writer {
 public:
  explicit Writer(Words& out) : out_(out) {}
  void word(uint32_t value) { out_.push_back(value); }
  void number(uint64_t value) { word(uint32_t(value)), word(uint32_t(value >> 32)); }
  template <typename First, typename Last>
  void fields(const First& first, const Last& last) {
    copy(&first, field_words(first, last));
  }
  template <typename T>
  void list(const T* all, uint32_t count) {
    static_assert(sizeof(T) % 4 == 0);
    word(count);
    copy(all, size_t(count) * (sizeof(T) / 4));
  }
  // `there`: one, or none.
  template <typename T>
  bool maybe(const T* one) {
    word(one != nullptr);
    return one != nullptr;
  }

 private:
  void copy(const void* from, size_t words) {
    if (!words) return;
    const size_t at = out_.size();
    out_.resize(at + words);
    std::memcpy(out_.data() + at, from, words * 4);
  }
  Words& out_;
};

// Reads them again, in the same order. Behind the end it gives zeros and is no longer good.
class Reader {
 public:
  explicit Reader(const Words& words) : at_(words.data()), end_(at_ + words.size()) {}
  bool good() const { return good_; }
  bool done() const { return good_ && at_ == end_; }
  uint32_t word() {
    const uint32_t* const from = take(1);
    return from ? *from : 0;
  }
  uint64_t number() {
    const uint64_t low = word();
    return low | uint64_t(word()) << 32;
  }
  template <typename First, typename Last>
  void fields(First& first, Last& last) {
    const size_t words = field_words(first, last);
    if (const uint32_t* const from = take(words)) std::memcpy(&first, from, words * 4);
  }
  template <typename T>
  std::vector<T> list() {
    const uint32_t count = word();
    std::vector<T> out;
    if (const uint32_t* const from = take(size_t(count) * (sizeof(T) / 4)); from && count) {
      out.resize(count);
      std::memcpy(out.data(), from, size_t(count) * sizeof(T));
    }
    return out;
  }

 private:
  const uint32_t* take(size_t count) {
    if (!good_ || count > size_t(end_ - at_)) {
      good_ = false;
      return nullptr;
    }
    const uint32_t* const from = at_;
    at_ += count;
    return from;
  }
  const uint32_t* at_;
  const uint32_t* end_;
  bool good_ = true;
};

bool put_stage(Writer& out, const VkPipelineShaderStageCreateInfo& stage, const KnownHandles& known) {
  const auto module = known.modules.find(handle_number(stage.module));
  if (stage.pNext || module == known.modules.end() || !stage.pName || std::strcmp(stage.pName, "main")) return false;
  out.fields(stage.flags, stage.stage);
  out.number(module->second.hash);
  const VkSpecializationInfo* const constants = stage.pSpecializationInfo;
  if (!out.maybe(constants)) return true;
  out.word(constants->mapEntryCount);
  for (uint32_t i = 0; i < constants->mapEntryCount; ++i) {
    const VkSpecializationMapEntry& entry = constants->pMapEntries[i];
    out.word(entry.constantID), out.word(entry.offset), out.word(uint32_t(entry.size));
  }
  if (constants->dataSize % 4) return false;
  out.list(static_cast<const uint32_t*>(constants->pData), uint32_t(constants->dataSize / 4));
  return true;
}

// A stage with memory of its own.
struct Stage {
  VkPipelineShaderStageCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
  std::vector<VkSpecializationMapEntry> entries;
  std::vector<uint32_t> data;
  VkSpecializationInfo constants{};

  void read(Reader& in, VkShaderModule module) {
    in.fields(info.flags, info.stage);
    in.number();  // the program's hash: its module is given
    info.module = module;
    info.pName = "main";
    if (!in.word()) return;
    for (uint32_t left = in.word(); left && in.good(); --left) {
      VkSpecializationMapEntry entry{};
      entry.constantID = in.word(), entry.offset = in.word(), entry.size = in.word();
      entries.push_back(entry);
    }
    data = in.list<uint32_t>();
    constants = {uint32_t(entries.size()), entries.data(), data.size() * 4, data.data()};
    info.pSpecializationInfo = &constants;
  }
};

VkResult make_compute(VkDevice device, const Functions& fn, Reader& in, const std::vector<VkShaderModule>& modules,
                      VkPipeline* out, VkPipelineCache cache) {
  VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  info.flags = in.word();
  if (modules.size() != 1) return VK_ERROR_UNKNOWN;
  Stage stage;
  stage.read(in, modules[0]);
  info.stage = stage.info;
  info.layout = reinterpret_cast<VkPipelineLayout>(in.number());
  if (!in.done()) return VK_ERROR_UNKNOWN;
  return fn.vkCreateComputePipelines(device, cache, 1, &info, nullptr, out);
}

VkResult make_graphics(VkDevice device, const Functions& fn, Reader& in, const std::vector<VkShaderModule>& modules,
                       VkPipeline* out, VkPipelineCache cache) {
  VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  info.flags = in.word();
  if (in.word() != modules.size()) return VK_ERROR_UNKNOWN;
  std::deque<Stage> stages;  // (their places stay)
  std::vector<VkPipelineShaderStageCreateInfo> stage_infos;
  for (const VkShaderModule module : modules) {
    stages.emplace_back().read(in, module);
    stage_infos.push_back(stages.back().info);
  }
  info.stageCount = uint32_t(stage_infos.size());
  info.pStages = stage_infos.data();

  VkPipelineVertexInputStateCreateInfo vertices{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  vertices.flags = in.word();
  const auto bindings = in.list<VkVertexInputBindingDescription>();
  const auto attributes = in.list<VkVertexInputAttributeDescription>();
  vertices.vertexBindingDescriptionCount = uint32_t(bindings.size());
  vertices.pVertexBindingDescriptions = bindings.data();
  vertices.vertexAttributeDescriptionCount = uint32_t(attributes.size());
  vertices.pVertexAttributeDescriptions = attributes.data();
  info.pVertexInputState = &vertices;

  VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  in.fields(assembly.flags, assembly.primitiveRestartEnable);
  info.pInputAssemblyState = &assembly;

  VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  viewport.flags = in.word(), viewport.viewportCount = in.word(), viewport.scissorCount = in.word();
  info.pViewportState = &viewport;

  VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  in.fields(raster.flags, raster.lineWidth);
  info.pRasterizationState = &raster;

  VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  in.fields(samples.flags, samples.minSampleShading);
  const auto mask = in.list<VkSampleMask>();
  in.fields(samples.alphaToCoverageEnable, samples.alphaToOneEnable);
  samples.pSampleMask = mask.empty() ? nullptr : mask.data();
  info.pMultisampleState = &samples;

  VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  if (in.word()) {
    in.fields(depth.flags, depth.maxDepthBounds);
    info.pDepthStencilState = &depth;
  }

  VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  std::vector<VkPipelineColorBlendAttachmentState> targets;
  if (in.word()) {
    in.fields(blend.flags, blend.logicOp);
    targets = in.list<VkPipelineColorBlendAttachmentState>();
    in.fields(blend.blendConstants[0], blend.blendConstants[3]);
    blend.attachmentCount = uint32_t(targets.size());
    blend.pAttachments = targets.data();
    info.pColorBlendState = &blend;
  }

  VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  std::vector<VkDynamicState> states;
  if (in.word()) {
    dynamic.flags = in.word();
    states = in.list<VkDynamicState>();
    dynamic.dynamicStateCount = uint32_t(states.size());
    dynamic.pDynamicStates = states.data();
    info.pDynamicState = &dynamic;
  }

  VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
  std::vector<VkFormat> formats;
  if (in.word()) {
    rendering.viewMask = in.word();
    formats = in.list<VkFormat>();
    in.fields(rendering.depthAttachmentFormat, rendering.stencilAttachmentFormat);
    rendering.colorAttachmentCount = uint32_t(formats.size());
    rendering.pColorAttachmentFormats = formats.data();
    info.pNext = &rendering;
  }
  info.layout = reinterpret_cast<VkPipelineLayout>(in.number());
  info.renderPass = reinterpret_cast<VkRenderPass>(in.number());
  info.subpass = in.word();
  if (!in.done()) return VK_ERROR_UNKNOWN;
  return fn.vkCreateGraphicsPipelines(device, cache, 1, &info, nullptr, out);
}

}  // namespace

uint64_t program_hash(const uint32_t* words, size_t count) {
  // Four of them side by side: the programs of the game are 22 MB at every start.
  const auto mix = [](uint64_t hash, uint64_t word) {
    hash = (hash ^ word) * 0x9E3779B97F4A7C15ull;
    return hash ^ hash >> 32;
  };
  uint64_t hash[4] = {count, 1, 2, 3}, block[4];
  size_t i = 0;
  for (; i + 8 <= count; i += 8) {
    std::memcpy(block, words + i, sizeof(block));
    for (size_t part = 0; part < 4; ++part) hash[part] = mix(hash[part], block[part]);
  }
  for (; i < count; ++i) hash[0] = mix(hash[0], words[i]);
  return mix(mix(mix(hash[0], hash[1]), hash[2]), hash[3]);
}

bool write_recipe(const VkSamplerCreateInfo& info, const KnownHandles&, Words& out) {
  if (info.pNext) return false;
  Writer(out).fields(info.flags, info.unnormalizedCoordinates);
  return true;
}

bool write_recipe(const VkDescriptorSetLayoutCreateInfo& info, const KnownHandles& known, Words& out) {
  if (info.pNext) return false;
  Writer to(out);
  to.word(info.flags), to.word(info.bindingCount);
  for (uint32_t b = 0; b < info.bindingCount; ++b) {
    const VkDescriptorSetLayoutBinding& one = info.pBindings[b];
    to.fields(one.binding, one.stageFlags);
    if (!to.maybe(one.pImmutableSamplers)) continue;
    for (uint32_t i = 0; i < one.descriptorCount; ++i) {
      const uint64_t sampler = handle_number(one.pImmutableSamplers[i]);
      if (!known.samplers.count(sampler)) return false;
      to.number(sampler);
    }
  }
  return true;
}

bool write_recipe(const VkPipelineLayoutCreateInfo& info, const KnownHandles& known, Words& out) {
  if (info.pNext) return false;
  Writer to(out);
  to.word(info.flags), to.word(info.setLayoutCount);
  for (uint32_t s = 0; s < info.setLayoutCount; ++s) {
    const uint64_t set = handle_number(info.pSetLayouts[s]);
    if (!known.sets.count(set)) return false;
    to.number(set);
  }
  to.list(info.pPushConstantRanges, info.pushConstantRangeCount);
  return true;
}

bool write_recipe(const VkRenderPassCreateInfo& info, const KnownHandles&, Words& out) {
  if (info.pNext) return false;
  Writer to(out);
  to.word(info.flags);
  to.list(info.pAttachments, info.attachmentCount);
  to.word(info.subpassCount);
  for (uint32_t s = 0; s < info.subpassCount; ++s) {
    const VkSubpassDescription& one = info.pSubpasses[s];
    to.fields(one.flags, one.pipelineBindPoint);
    to.list(one.pInputAttachments, one.inputAttachmentCount);
    to.list(one.pColorAttachments, one.colorAttachmentCount);
    to.list(one.pResolveAttachments, one.pResolveAttachments ? one.colorAttachmentCount : 0);
    to.list(one.pDepthStencilAttachment, one.pDepthStencilAttachment ? 1 : 0);
    to.list(one.pPreserveAttachments, one.preserveAttachmentCount);
  }
  to.list(info.pDependencies, info.dependencyCount);
  return true;
}

bool write_recipe(const VkComputePipelineCreateInfo& info, const KnownHandles& known, Words& out) {
  const uint64_t layout = handle_number(info.layout);
  if (info.pNext || info.basePipelineHandle || !known.layouts.count(layout)) return false;
  Writer to(out);
  to.word(kCompute), to.word(info.flags);
  if (!put_stage(to, info.stage, known)) return false;
  to.number(layout);
  return true;
}

bool write_recipe(const VkGraphicsPipelineCreateInfo& info, const KnownHandles& known, Words& out) {
  const auto* const rendering = static_cast<const VkPipelineRenderingCreateInfo*>(info.pNext);
  if (rendering && (rendering->sType != VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO || rendering->pNext)) return false;
  const uint64_t layout = handle_number(info.layout), pass = handle_number(info.renderPass);
  if (!known.layouts.count(layout) || (pass && !known.passes.count(pass))) return false;
  if (info.basePipelineHandle || info.pTessellationState || !info.pVertexInputState || !info.pInputAssemblyState ||
      !info.pViewportState || !info.pRasterizationState || !info.pMultisampleState) {
    return false;
  }
  const auto more = [](const auto* state) { return state && state->pNext; };
  if (more(info.pVertexInputState) || more(info.pInputAssemblyState) || more(info.pViewportState) ||
      more(info.pRasterizationState) || more(info.pMultisampleState) || more(info.pDepthStencilState) ||
      more(info.pColorBlendState) || more(info.pDynamicState) || info.pViewportState->pViewports ||
      info.pViewportState->pScissors) {
    return false;
  }
  Writer to(out);
  to.word(kGraphics), to.word(info.flags), to.word(info.stageCount);
  for (uint32_t i = 0; i < info.stageCount; ++i) {
    if (!put_stage(to, info.pStages[i], known)) return false;
  }
  const VkPipelineVertexInputStateCreateInfo& vertices = *info.pVertexInputState;
  to.word(vertices.flags);
  to.list(vertices.pVertexBindingDescriptions, vertices.vertexBindingDescriptionCount);
  to.list(vertices.pVertexAttributeDescriptions, vertices.vertexAttributeDescriptionCount);
  to.fields(info.pInputAssemblyState->flags, info.pInputAssemblyState->primitiveRestartEnable);
  to.word(info.pViewportState->flags), to.word(info.pViewportState->viewportCount);
  to.word(info.pViewportState->scissorCount);
  to.fields(info.pRasterizationState->flags, info.pRasterizationState->lineWidth);
  const VkPipelineMultisampleStateCreateInfo& samples = *info.pMultisampleState;
  to.fields(samples.flags, samples.minSampleShading);
  to.list(samples.pSampleMask, samples.pSampleMask ? (uint32_t(samples.rasterizationSamples) + 31) / 32 : 0);
  to.fields(samples.alphaToCoverageEnable, samples.alphaToOneEnable);
  if (to.maybe(info.pDepthStencilState)) to.fields(info.pDepthStencilState->flags, info.pDepthStencilState->maxDepthBounds);
  if (to.maybe(info.pColorBlendState)) {
    const VkPipelineColorBlendStateCreateInfo& blend = *info.pColorBlendState;
    to.fields(blend.flags, blend.logicOp);
    to.list(blend.pAttachments, blend.attachmentCount);
    to.fields(blend.blendConstants[0], blend.blendConstants[3]);
  }
  if (to.maybe(info.pDynamicState)) {
    to.word(info.pDynamicState->flags);
    to.list(info.pDynamicState->pDynamicStates, info.pDynamicState->dynamicStateCount);
  }
  if (to.maybe(rendering)) {
    to.word(rendering->viewMask);
    to.list(rendering->pColorAttachmentFormats, rendering->colorAttachmentCount);
    to.fields(rendering->depthAttachmentFormat, rendering->stencilAttachmentFormat);
  }
  to.number(layout), to.number(pass), to.word(info.subpass);
  return true;
}

VkResult make_recipe(VkDevice device, const Functions& fn, const Words& recipe, const std::vector<VkShaderModule>& modules,
                     VkPipeline* out, VkPipelineCache cache) {
  Reader in(recipe);
  switch (in.word()) {
    case kGraphics: return make_graphics(device, fn, in, modules, out, cache);
    case kCompute: return make_compute(device, fn, in, modules, out, cache);
    default: return VK_ERROR_UNKNOWN;
  }
}

}  // namespace bf::render::backend
