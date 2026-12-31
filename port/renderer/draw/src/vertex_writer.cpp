// The texels of a resolve written into the guest buffer on the GPU (vertex_writer.h).
#include "vertex_writer.h"

#include "vertex_resolves.h"

namespace bf::render::draw {
namespace {

// The SPIR-V of ../shaders/vertex_write.comp and vertex_rows.comp, written by test/run.py (kVertexWrite, kVertexRows).
#include "vertex_write_spirv.inc"

struct Constants {
  uint32_t place[4];
  uint32_t form[4];
  float scale[4];
};

void fail(std::string* error, const char* what, VkResult result) {
  if (error) *error = std::string(what) + ": " + backend::result_name(result);
}

}  // namespace

bool VertexWriter::make(Pass& pass, const uint32_t* code, size_t bytes, VkDescriptorType written, const char* name,
                        std::string* error) {
  const auto& fn = device_->fn;
  const VkDevice d = device_->handle;
  const auto good = [&](const char* what, VkResult result) {
    if (result != VK_SUCCESS) fail(error, what, result);
    return result == VK_SUCCESS;
  };
  VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  module.codeSize = bytes;
  module.pCode = code;
  bool ok = good("vkCreateShaderModule", fn.vkCreateShaderModule(d, &module, nullptr, &pass.module));

  VkDescriptorSetLayoutBinding bindings[2] = {};
  bindings[0].binding = 0;
  bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  bindings[0].descriptorCount = 1;
  bindings[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
  bindings[0].pImmutableSamplers = &point_;
  bindings[1].binding = 1;
  bindings[1].descriptorType = written;
  bindings[1].descriptorCount = 1;
  bindings[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
  VkDescriptorSetLayoutCreateInfo sets{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  sets.bindingCount = 2;
  sets.pBindings = bindings;
  ok = ok && good("vkCreateDescriptorSetLayout", fn.vkCreateDescriptorSetLayout(d, &sets, nullptr, &pass.set_layout));

  const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Constants)};
  VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  layout.setLayoutCount = 1;
  layout.pSetLayouts = &pass.set_layout;
  layout.pushConstantRangeCount = 1;
  layout.pPushConstantRanges = &range;
  ok = ok && good("vkCreatePipelineLayout", fn.vkCreatePipelineLayout(d, &layout, nullptr, &pass.layout));

  VkComputePipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  pipeline.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
  pipeline.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  pipeline.stage.module = pass.module;
  pipeline.stage.pName = "main";
  pipeline.layout = pass.layout;
  ok = ok && good("vkCreateComputePipelines",
                  fn.vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &pipeline, nullptr, &pass.pipeline));
  if (ok) device_->name(VK_OBJECT_TYPE_PIPELINE, uint64_t(pass.pipeline), name);
  return ok;
}

bool VertexWriter::create(backend::Device& device, backend::Queue& queue, std::string* error) {
  destroy();
  device_ = &device;
  queue_ = &queue;
  VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  const VkResult made = device.fn.vkCreateSampler(device.handle, &sampler, nullptr, &point_);
  if (made != VK_SUCCESS) fail(error, "vkCreateSampler", made);
  const bool ok =
      made == VK_SUCCESS &&
      make(words_, kVertexWrite, sizeof(kVertexWrite), VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, "vertex resolves", error) &&
      make(rows_, kVertexRows, sizeof(kVertexRows), VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, "resolves in rows", error);
  if (!ok) destroy();
  return ok;
}

void VertexWriter::destroy() {
  if (device_) {
    const auto& fn = device_->fn;
    const VkDevice d = device_->handle;
    for (const Pool& p : pools_) fn.vkDestroyDescriptorPool(d, p.pool, nullptr);
    for (const Pass* pass : {&words_, &rows_}) {
      if (pass->pipeline) fn.vkDestroyPipeline(d, pass->pipeline, nullptr);
      if (pass->layout) fn.vkDestroyPipelineLayout(d, pass->layout, nullptr);
      if (pass->set_layout) fn.vkDestroyDescriptorSetLayout(d, pass->set_layout, nullptr);
      if (pass->module) fn.vkDestroyShaderModule(d, pass->module, nullptr);
    }
    if (point_) fn.vkDestroySampler(d, point_, nullptr);
  }
  pools_.clear();
  current_ = 0;
  words_ = rows_ = Pass();
  point_ = VK_NULL_HANDLE;
  device_ = nullptr;
  queue_ = nullptr;
}

VkDescriptorSet VertexWriter::allocate_set(const Pass& pass) {
  const auto& fn = device_->fn;
  if (current_ >= pools_.size() || pools_[current_].used == kSetsPerPool) {
    // A pool whose sets the queue has read is used again.
    current_ = pools_.size();
    for (size_t i = 0; i < pools_.size(); ++i) {
      Pool& p = pools_[i];
      if (p.used < kSetsPerPool || p.open || !queue_->passed(p.point)) continue;
      if (fn.vkResetDescriptorPool(device_->handle, p.pool, 0) != VK_SUCCESS) return VK_NULL_HANDLE;
      p.used = 0;
      current_ = i;
      break;
    }
    if (current_ == pools_.size()) {
      const VkDescriptorPoolSize sizes[3] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSetsPerPool},
                                             {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kSetsPerPool},
                                             {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kSetsPerPool}};
      VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
      info.maxSets = kSetsPerPool;
      info.poolSizeCount = 3;
      info.pPoolSizes = sizes;
      Pool made;
      if (fn.vkCreateDescriptorPool(device_->handle, &info, nullptr, &made.pool) != VK_SUCCESS) return VK_NULL_HANDLE;
      pools_.push_back(made);
    }
  }
  Pool& p = pools_[current_];
  VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  info.descriptorPool = p.pool;
  info.descriptorSetCount = 1;
  info.pSetLayouts = &pass.set_layout;
  VkDescriptorSet set = VK_NULL_HANDLE;
  if (fn.vkAllocateDescriptorSets(device_->handle, &info, &set) != VK_SUCCESS) return VK_NULL_HANDLE;
  ++p.used;
  p.open = true;
  return set;
}

void VertexWriter::run(VkCommandBuffer cmd, const Pass& pass, VkDescriptorSet set, VkImageView source,
                       VkWriteDescriptorSet written, const ResolvedTexture::GuestLayout& layout, uint32_t first_word) {
  VkDescriptorImageInfo image{};
  image.imageView = source;
  image.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  VkWriteDescriptorSet writes[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, written};
  writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  writes[0].pImageInfo = &image;
  for (uint32_t i = 0; i < 2; ++i) {
    writes[i].dstSet = set;
    writes[i].dstBinding = i;
    writes[i].descriptorCount = 1;
  }
  const auto& fn = device_->fn;
  fn.vkUpdateDescriptorSets(device_->handle, 2, writes, 0, nullptr);
  const uint32_t words = vertex_resolve_words(layout.guest_format);
  Constants c{};
  c.place[0] = first_word;
  c.place[1] = layout.width;
  c.place[2] = layout.height;
  c.place[3] = layout.pitch ? layout.pitch : layout.width;
  c.form[0] = layout.tiled ? 1u : 0u;
  c.form[1] = layout.endian;
  c.form[2] = words;
  c.form[3] = words == 1 ? 2u : words == 2 ? 3u : 4u;
  c.scale[0] = layout.scale_x;
  c.scale[1] = layout.scale_y;
  fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pass.pipeline);
  fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pass.layout, 0, 1, &set, 0, nullptr);
  fn.vkCmdPushConstants(cmd, pass.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(c), &c);
  fn.vkCmdDispatch(cmd, (layout.width + 7) / 8, (layout.height + 7) / 8, 1);
}

bool VertexWriter::write(VkCommandBuffer cmd, VkImageView source, VkBuffer guest, VkDeviceSize guest_bytes,
                         const ResolvedTexture::GuestLayout& layout, uint32_t reach) {
  if (!device_ || !cmd || !source || !guest || !vertex_resolve_words(layout.guest_format) || !reach ||
      uint64_t(layout.address) + reach > guest_bytes) {
    return false;
  }
  const VkDescriptorSet set = allocate_set(words_);
  if (!set) return false;
  // The buffer from the layout's first bytes on, as the device wants a storage buffer's offset.
  const VkDeviceSize alignment = device_->properties.limits.minStorageBufferOffsetAlignment;
  const VkDeviceSize base = layout.address / alignment * alignment;
  const VkDescriptorBufferInfo buffer{guest, base, layout.address + reach - base};
  VkWriteDescriptorSet written{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
  written.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  written.pBufferInfo = &buffer;
  run(cmd, words_, set, source, written, layout, uint32_t(layout.address - base) / 4u);
  return true;
}

bool VertexWriter::write_rows(VkCommandBuffer cmd, VkImageView source, VkImageView rows,
                              const ResolvedTexture::GuestLayout& layout) {
  if (!device_ || !cmd || !source || !rows || !layout.valid || !layout.tiled || layout.pitch != layout.width ||
      vertex_resolve_words(layout.guest_format) != 4) {
    return false;
  }
  const VkDescriptorSet set = allocate_set(rows_);
  if (!set) return false;
  const VkDescriptorImageInfo image{VK_NULL_HANDLE, rows, VK_IMAGE_LAYOUT_GENERAL};
  VkWriteDescriptorSet written{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
  written.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
  written.pImageInfo = &image;
  run(cmd, rows_, set, source, written, layout, 0);
  return true;
}

void VertexWriter::close(uint64_t point) {
  for (Pool& p : pools_) {
    if (!p.open) continue;
    p.open = false;
    p.point = point;
  }
}

}  // namespace bf::render::draw
