// A create call written down in words, so that it can be compared with another one and made on another thread later.
//
// Two calls with the same words make the same thing. A sampler, a layout and a render pass stand in them as their
// handles, which the pool (pool.h) gives out once for each content. A program stands as the hash of its SPIR-V, since
// an effect gives its modules back as soon as its pipelines are made.
//
// It knows what this program's create calls use. For anything else the answer is false, and the caller goes to the
// driver with the call as it is. Host C++20.
#pragma once

#include "vk.h"

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace bf::render::backend {

using Words = std::vector<uint32_t>;

struct Program {
  uint64_t hash = 0;  // program_hash of the words
  std::shared_ptr<const Words> words;
};
uint64_t program_hash(const uint32_t* words, size_t count);

// The handles that mean the same for as long as the device lives, and the modules there are now.
struct KnownHandles {
  std::unordered_set<uint64_t> samplers, sets, layouts, passes;
  std::unordered_map<uint64_t, Program> modules;
};
template <typename Handle>
uint64_t handle_number(Handle handle) {
  return reinterpret_cast<uint64_t>(handle);
}

// False for what they do not know; `out` is of no use then.
bool write_recipe(const VkSamplerCreateInfo& info, const KnownHandles& known, Words& out);
bool write_recipe(const VkDescriptorSetLayoutCreateInfo& info, const KnownHandles& known, Words& out);
bool write_recipe(const VkPipelineLayoutCreateInfo& info, const KnownHandles& known, Words& out);
bool write_recipe(const VkRenderPassCreateInfo& info, const KnownHandles& known, Words& out);
bool write_recipe(const VkGraphicsPipelineCreateInfo& info, const KnownHandles& known, Words& out);
bool write_recipe(const VkComputePipelineCreateInfo& info, const KnownHandles& known, Words& out);

// Makes the pipeline that a recipe of the last two describes. `modules`: those of its stages, in their order. `cache`:
// where the driver looks for its results of earlier runs and puts the new ones.
VkResult make_recipe(VkDevice device, const Functions& fn, const Words& recipe, const std::vector<VkShaderModule>& modules,
                     VkPipeline* out, VkPipelineCache cache = VK_NULL_HANDLE);

}  // namespace bf::render::backend
