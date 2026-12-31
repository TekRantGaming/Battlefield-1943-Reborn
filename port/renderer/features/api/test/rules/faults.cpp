// The checking layer's own test: a program without a window that does each thing once right and once wrong, each with a
// picture or a buffer of its own name. It prints what the layer must say, "<kind> <name>" on a line, where no picture is
// to blame with words that must be in what it says; run.py compares.
// With a second argument it reads back what BF_RULES_PAINT leaves in a picture that nobody has written.
//
// Usage: faults <folder of the shaders> [paint]
#include "../../../../backend/backend.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

using namespace bf::render::backend;

namespace {

Instance g_instance;
Device g_device;
Allocator g_memory;
CommandPool g_pool;
VkCommandBuffer g_cmd = VK_NULL_HANDLE;
VkDescriptorSetLayout g_layout = VK_NULL_HANDLE;
VkPipelineLayout g_pipeline_layout = VK_NULL_HANDLE;
VkDescriptorPool g_sets = VK_NULL_HANDLE;
VkPipeline g_compute = VK_NULL_HANDLE, g_draw = VK_NULL_HANDLE;
// For buffers: the shader copies 64 words of its first into its second, whose place is a dynamic offset.
VkDescriptorSetLayout g_buffer_layout = VK_NULL_HANDLE;
VkPipelineLayout g_buffer_pipeline_layout = VK_NULL_HANDLE;
VkPipeline g_words = VK_NULL_HANDLE;
std::string g_folder;

void check(bool ok, const char* what) {
  if (ok) return;
  std::fprintf(stderr, "faults: %s failed\n", what);
  std::exit(2);
}
void check(VkResult r, const char* what) { check(r == VK_SUCCESS, what); }

struct Picture {
  Image image;
  VkImageView view = VK_NULL_HANDLE;
};
constexpr VkImageUsageFlags kAllUses = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                       VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
constexpr VkImageUsageFlags kInPlace = kAllUses | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
constexpr VkAccessFlags kTargetAccess = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
Picture picture(const char* name, VkImageUsageFlags usage = kAllUses) {
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D, info.format = VK_FORMAT_R8G8B8A8_UNORM, info.extent = {64, 64, 1};
  info.mipLevels = info.arrayLayers = 1, info.samples = VK_SAMPLE_COUNT_1_BIT, info.usage = usage;
  Picture p;
  check(g_memory.make_image(info, MemoryUse::kDevice, p.image), "an image");
  VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  view.image = p.image.handle, view.viewType = VK_IMAGE_VIEW_TYPE_2D, view.format = info.format;
  view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (usage & ~(VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT))
    check(g_device.fn.vkCreateImageView(g_device.handle, &view, nullptr, &p.view), "a view");
  g_device.name(VK_OBJECT_TYPE_IMAGE, uint64_t(p.image.handle), name);
  return p;
}

constexpr VkBufferUsageFlags kBufferUses = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                           VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                                           VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
constexpr VkDeviceSize kBufferBytes = 4096;
Buffer buffer(const char* name, VkBufferUsageFlags usage = kBufferUses) {
  Buffer b;
  check(g_memory.make_buffer(kBufferBytes, usage, MemoryUse::kDevice, b), "a buffer");
  g_device.name(VK_OBJECT_TYPE_BUFFER, uint64_t(b.handle), name);
  return b;
}

constexpr VkPipelineStageFlags kCopy = VK_PIPELINE_STAGE_TRANSFER_BIT, kCompute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                               kPixel = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, kTarget = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                               kTop = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
constexpr VkImageLayout kNone = VK_IMAGE_LAYOUT_UNDEFINED, kGeneral = VK_IMAGE_LAYOUT_GENERAL,
                        kFrom = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, kTo = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        kRead = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, kDraw = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

void barrier(const Picture& p, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags src, VkAccessFlags src_access,
             VkPipelineStageFlags dst, VkAccessFlags dst_access) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.oldLayout = from, b.newLayout = to, b.srcAccessMask = src_access, b.dstAccessMask = dst_access;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = p.image.handle, b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  g_device.fn.vkCmdPipelineBarrier(g_cmd, src, dst, 0, 0, nullptr, 0, nullptr, 1, &b);
}
// A barrier for every buffer, or for one of them.
void barrier(VkPipelineStageFlags src, VkAccessFlags src_access, VkPipelineStageFlags dst, VkAccessFlags dst_access,
             const Buffer* one = nullptr) {
  const VkMemoryBarrier m{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, src_access, dst_access};
  VkBufferMemoryBarrier b{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
  b.srcAccessMask = src_access, b.dstAccessMask = dst_access, b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  if (one) b.buffer = one->handle, b.size = VK_WHOLE_SIZE;
  g_device.fn.vkCmdPipelineBarrier(g_cmd, src, dst, 0, one ? 0 : 1, &m, one ? 1 : 0, &b, 0, nullptr);
}
void fill(const Buffer& b) { g_device.fn.vkCmdFillBuffer(g_cmd, b.handle, 0, VK_WHOLE_SIZE, 0); }
void copy(const Buffer& from, const Buffer& to) {
  const VkBufferCopy r{0, 0, kBufferBytes};
  g_device.fn.vkCmdCopyBuffer(g_cmd, from.handle, to.handle, 1, &r);
}
VkDescriptorSet words(const Buffer& from, const Buffer& to) {
  VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  info.descriptorPool = g_sets, info.descriptorSetCount = 1, info.pSetLayouts = &g_buffer_layout;
  VkDescriptorSet out = VK_NULL_HANDLE;
  check(g_device.fn.vkAllocateDescriptorSets(g_device.handle, &info, &out), "a set of buffers");
  const VkDescriptorBufferInfo buffers[2] = {{from.handle, 0, 256}, {to.handle, 0, 1024}};
  VkWriteDescriptorSet w[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
  for (uint32_t i = 0; i < 2; ++i) {
    w[i].dstSet = out, w[i].dstBinding = i, w[i].descriptorCount = 1, w[i].pBufferInfo = &buffers[i];
    w[i].descriptorType = i ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  }
  g_device.fn.vkUpdateDescriptorSets(g_device.handle, 2, w, 0, nullptr);
  return out;
}
void dispatch_words(VkDescriptorSet s, uint32_t offset) {
  g_device.fn.vkCmdBindPipeline(g_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_words);
  g_device.fn.vkCmdBindDescriptorSets(g_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_buffer_pipeline_layout, 0, 1, &s, 1, &offset);
  g_device.fn.vkCmdDispatch(g_cmd, 1, 1, 1);
}
// The same as often as `counts` says: a buffer of ones, filled here.
void dispatch_counted(VkDescriptorSet s, const Buffer& counts) {
  static const auto dispatch = reinterpret_cast<PFN_vkCmdDispatchIndirect>(
      g_device.fn.vkGetDeviceProcAddr(g_device.handle, "vkCmdDispatchIndirect"));
  const uint32_t offset = 0;
  g_device.fn.vkCmdFillBuffer(g_cmd, counts.handle, 0, VK_WHOLE_SIZE, 1);
  barrier(kCopy, VK_ACCESS_TRANSFER_WRITE_BIT, kCompute | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
          VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT);
  g_device.fn.vkCmdBindPipeline(g_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_words);
  g_device.fn.vkCmdBindDescriptorSets(g_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_buffer_pipeline_layout, 0, 1, &s, 1, &offset);
  dispatch(g_cmd, counts.handle, 0);
}
void clear(const Picture& p, VkImageLayout layout = kTo) {
  const VkClearColorValue value{{0.25f, 0.5f, 0.75f, 1.0f}};
  const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  g_device.fn.vkCmdClearColorImage(g_cmd, p.image.handle, layout, &value, 1, &range);
}
// The picture with something in it, ready for `layout`.
void filled(const Picture& p, VkImageLayout layout, VkPipelineStageFlags stages, VkAccessFlags access) {
  barrier(p, kNone, kTo, kTop, 0, kCopy, VK_ACCESS_TRANSFER_WRITE_BIT);
  clear(p);
  barrier(p, kTo, layout, kCopy, VK_ACCESS_TRANSFER_WRITE_BIT, stages, access);
}
void copy(const Picture& from, VkImageLayout from_layout, const Picture& to) {
  VkImageCopy r{};
  r.srcSubresource = r.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, r.extent = {64, 64, 1};
  g_device.fn.vkCmdCopyImage(g_cmd, from.image.handle, from_layout, to.image.handle, kTo, 1, &r);
}
// A target for a copy, ready to be written.
Picture target() {
  const Picture p = picture("a target");
  barrier(p, kNone, kTo, kTop, 0, kCopy, VK_ACCESS_TRANSFER_WRITE_BIT);
  return p;
}
// A set that names the first picture as read by the shader and the second as written by it.
VkDescriptorSet set(const Picture& read, VkImageLayout layout, const Picture& write) {
  VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  info.descriptorPool = g_sets, info.descriptorSetCount = 1, info.pSetLayouts = &g_layout;
  VkDescriptorSet out = VK_NULL_HANDLE;
  check(g_device.fn.vkAllocateDescriptorSets(g_device.handle, &info, &out), "a set");
  const VkDescriptorImageInfo images[2] = {{g_device.fallback_sampler("faults"), read.view, layout}, {VK_NULL_HANDLE, write.view, kGeneral}};
  VkWriteDescriptorSet w[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
  for (uint32_t i = 0; i < 2; ++i) {
    w[i].dstSet = out, w[i].dstBinding = i, w[i].descriptorCount = 1, w[i].pImageInfo = &images[i];
    w[i].descriptorType = i ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  }
  g_device.fn.vkUpdateDescriptorSets(g_device.handle, 2, w, 0, nullptr);
  return out;
}
void dispatch(VkDescriptorSet s) {
  g_device.fn.vkCmdBindPipeline(g_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_compute);
  g_device.fn.vkCmdBindDescriptorSets(g_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_pipeline_layout, 0, 1, &s, 0, nullptr);
  g_device.fn.vkCmdDispatch(g_cmd, 8, 8, 1);
}
Picture storage(const char* name = "a storage picture") {
  const Picture p = picture(name);
  barrier(p, kNone, kGeneral, kTop, 0, kCompute, VK_ACCESS_SHADER_WRITE_BIT);
  return p;
}
void draw(const Picture& into, VkAttachmentLoadOp load, VkDescriptorSet s = VK_NULL_HANDLE,
          VkAttachmentStoreOp store = VK_ATTACHMENT_STORE_OP_STORE, const Buffer* indices = nullptr) {
  VkRenderingAttachmentInfo a{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  a.imageView = into.view, a.imageLayout = kDraw, a.loadOp = load, a.storeOp = store;
  VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
  info.renderArea.extent = {64, 64}, info.layerCount = 1, info.colorAttachmentCount = 1, info.pColorAttachments = &a;
  g_device.fn.vkCmdBeginRendering(g_cmd, &info);
  if (s) {
    g_device.fn.vkCmdBindPipeline(g_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_draw);
    g_device.fn.vkCmdBindDescriptorSets(g_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_pipeline_layout, 0, 1, &s, 0, nullptr);
    if (indices) {
      g_device.fn.vkCmdBindIndexBuffer(g_cmd, indices->handle, 0, VK_INDEX_TYPE_UINT16);
      g_device.fn.vkCmdDrawIndexed(g_cmd, 3, 1, 0, 0, 0);
    } else {
      g_device.fn.vkCmdDraw(g_cmd, 3, 1, 0, 0);
    }
  }
  g_device.fn.vkCmdEndRendering(g_cmd);
}
// The same with a render pass that takes the picture from one layout and leaves it in another.
void draw_pass(const Picture& into, VkImageLayout from, VkImageLayout to) {
  VkAttachmentDescription a{};
  a.format = VK_FORMAT_R8G8B8A8_UNORM, a.samples = VK_SAMPLE_COUNT_1_BIT, a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  a.storeOp = VK_ATTACHMENT_STORE_OP_STORE, a.initialLayout = from, a.finalLayout = to;
  const VkAttachmentReference ref{0, kDraw};
  VkSubpassDescription sub{};
  sub.colorAttachmentCount = 1, sub.pColorAttachments = &ref;
  const VkSubpassDependency d[2] = {
      {VK_SUBPASS_EXTERNAL, 0, kCopy, kTarget, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0},
      {0, VK_SUBPASS_EXTERNAL, kTarget, kCopy, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, 0}};
  VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
  info.attachmentCount = 1, info.pAttachments = &a, info.subpassCount = 1, info.pSubpasses = &sub;
  info.dependencyCount = 2, info.pDependencies = d;
  VkRenderPass pass = VK_NULL_HANDLE;
  check(g_device.fn.vkCreateRenderPass(g_device.handle, &info, nullptr, &pass), "a render pass");
  VkFramebufferCreateInfo frame{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
  frame.renderPass = pass, frame.attachmentCount = 1, frame.pAttachments = &into.view, frame.width = frame.height = 64, frame.layers = 1;
  VkFramebuffer framebuffer = VK_NULL_HANDLE;
  check(g_device.fn.vkCreateFramebuffer(g_device.handle, &frame, nullptr, &framebuffer), "a framebuffer");
  VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  begin.renderPass = pass, begin.framebuffer = framebuffer, begin.renderArea.extent = {64, 64};
  g_device.fn.vkCmdBeginRenderPass(g_cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
  g_device.fn.vkCmdEndRenderPass(g_cmd);
}

VkShaderModule shader(const char* name) {
  std::ifstream f(g_folder + "/" + name + ".spv", std::ios::binary);
  const std::string code((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  check(!code.empty(), name);
  VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  info.codeSize = code.size(), info.pCode = reinterpret_cast<const uint32_t*>(code.data());
  VkShaderModule out = VK_NULL_HANDLE;
  check(g_device.fn.vkCreateShaderModule(g_device.handle, &info, nullptr, &out), name);
  return out;
}

// A graphics pipeline for a picture of the test, with what is said of it.
struct Wants {
  const char *vertex = "full.vert", *pixel = "read.frag";
  VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
  VkPipelineLayout layout = VK_NULL_HANDLE;  // g_pipeline_layout
  bool dynamic = false;                      // the viewport and the scissor are set while recording
  VkRenderPass pass = VK_NULL_HANDLE;        // in place of a pass without an object
};
VkPipeline graphics(const Wants& w) {
  const VkPipelineShaderStageCreateInfo stages[2] = {
      {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, shader(w.vertex), "main", nullptr},
      {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, shader(w.pixel), "main", nullptr}};
  VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  const VkViewport viewport{0, 0, 64, 64, 0, 1};
  const VkRect2D scissor{{0, 0}, {64, 64}};
  VkPipelineViewportStateCreateInfo view{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  view.viewportCount = view.scissorCount = 1, view.pViewports = &viewport, view.pScissors = &scissor;
  VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  raster.lineWidth = 1.0f;
  VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineColorBlendAttachmentState state{};
  state.colorWriteMask = 0xF;
  VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  blend.attachmentCount = 1, blend.pAttachments = &state;
  VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
  rendering.colorAttachmentCount = 1, rendering.pColorAttachmentFormats = &w.format;
  const VkDynamicState states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dynamic.dynamicStateCount = 2, dynamic.pDynamicStates = states;
  VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &rendering};
  info.stageCount = 2, info.pStages = stages, info.pVertexInputState = &input, info.pInputAssemblyState = &assembly;
  info.pViewportState = &view, info.pRasterizationState = &raster, info.pMultisampleState = &samples, info.pColorBlendState = &blend;
  if (w.dynamic) info.pDynamicState = &dynamic;
  if (w.pass) info.pNext = nullptr, info.renderPass = w.pass;
  info.layout = w.layout ? w.layout : g_pipeline_layout;
  VkPipeline out = VK_NULL_HANDLE;
  check(g_device.fn.vkCreateGraphicsPipelines(g_device.handle, VK_NULL_HANDLE, 1, &info, nullptr, &out), "a graphics pipeline");
  return out;
}

void make_pipelines() {
  const VkShaderStageFlags both = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  const VkDescriptorSetLayoutBinding bindings[2] = {{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, both, nullptr},
                                                    {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, both, nullptr}};
  VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  layout.bindingCount = 2, layout.pBindings = bindings;
  check(g_device.fn.vkCreateDescriptorSetLayout(g_device.handle, &layout, nullptr, &g_layout), "a set layout");
  VkPipelineLayoutCreateInfo whole{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  whole.setLayoutCount = 1, whole.pSetLayouts = &g_layout;
  check(g_device.fn.vkCreatePipelineLayout(g_device.handle, &whole, nullptr, &g_pipeline_layout), "a pipeline layout");
  const VkDescriptorPoolSize sizes[4] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 64}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 64},
                                         {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 64}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 64}};
  VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool.maxSets = 64, pool.poolSizeCount = 4, pool.pPoolSizes = sizes;
  check(g_device.fn.vkCreateDescriptorPool(g_device.handle, &pool, nullptr, &g_sets), "a descriptor pool");

  VkComputePipelineCreateInfo compute{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  compute.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, shader("read.comp"), "main", nullptr};
  compute.layout = g_pipeline_layout;
  check(g_device.fn.vkCreateComputePipelines(g_device.handle, VK_NULL_HANDLE, 1, &compute, nullptr, &g_compute), "the compute pipeline");
  const VkDescriptorSetLayoutBinding buffers[2] = {{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
                                                   {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
  layout.pBindings = buffers;
  check(g_device.fn.vkCreateDescriptorSetLayout(g_device.handle, &layout, nullptr, &g_buffer_layout), "a set layout for buffers");
  whole.pSetLayouts = &g_buffer_layout;
  check(g_device.fn.vkCreatePipelineLayout(g_device.handle, &whole, nullptr, &g_buffer_pipeline_layout), "a pipeline layout for buffers");
  compute.stage.module = shader("words.comp"), compute.layout = g_buffer_pipeline_layout;
  check(g_device.fn.vkCreateComputePipelines(g_device.handle, VK_NULL_HANDLE, 1, &compute, nullptr, &g_words), "the pipeline for buffers");

  g_draw = graphics({});
}

VkPipelineLayout layout_with(VkDescriptorSetLayout set, uint32_t push);
// Fills the picture and halves it `draws` times in one pass, whose shader reads its own target in place. `named`: the picture
// that the set names for that. `dst`, `dst_access`: what the barrier before the pass is for.
void halved(const Picture& p, const Picture& named, uint32_t draws, VkPipelineStageFlags dst, VkAccessFlags dst_access) {
  static VkRenderPass pass = VK_NULL_HANDLE;
  static VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
  static VkPipelineLayout layout = VK_NULL_HANDLE;
  static VkPipeline pipeline = VK_NULL_HANDLE;
  static VkDescriptorPool pool = VK_NULL_HANDLE;
  const auto& fn = g_device.fn;
  if (!pass) {
    VkAttachmentDescription a{};
    a.format = VK_FORMAT_R8G8B8A8_UNORM, a.samples = VK_SAMPLE_COUNT_1_BIT, a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE, a.initialLayout = a.finalLayout = kGeneral;
    const VkAttachmentReference ref{0, kGeneral};
    VkSubpassDescription sub{};
    sub.colorAttachmentCount = sub.inputAttachmentCount = 1, sub.pColorAttachments = sub.pInputAttachments = &ref;
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = 1, info.pAttachments = &a, info.subpassCount = 1, info.pSubpasses = &sub;
    check(fn.vkCreateRenderPass(g_device.handle, &info, nullptr, &pass), "a render pass that reads its target");
    const VkDescriptorSetLayoutBinding one{0, VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo sets{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    sets.bindingCount = 1, sets.pBindings = &one;
    check(fn.vkCreateDescriptorSetLayout(g_device.handle, &sets, nullptr, &set_layout), "a layout for a target read in place");
    layout = layout_with(set_layout, 0);
    pipeline = graphics({.pixel = "halve.frag", .layout = layout, .pass = pass});
    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 16};
    VkDescriptorPoolCreateInfo pools{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pools.maxSets = 16, pools.poolSizeCount = 1, pools.pPoolSizes = &size;
    check(fn.vkCreateDescriptorPool(g_device.handle, &pools, nullptr, &pool), "a pool for targets read in place");
  }
  barrier(p, kNone, kTo, kTop, 0, kCopy, VK_ACCESS_TRANSFER_WRITE_BIT);
  clear(p);
  barrier(p, kTo, kGeneral, kCopy, VK_ACCESS_TRANSFER_WRITE_BIT, dst, dst_access);
  VkFramebufferCreateInfo frame{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
  frame.renderPass = pass, frame.attachmentCount = 1, frame.pAttachments = &p.view, frame.width = frame.height = 64, frame.layers = 1;
  VkFramebuffer framebuffer = VK_NULL_HANDLE;
  check(fn.vkCreateFramebuffer(g_device.handle, &frame, nullptr, &framebuffer), "a framebuffer");
  VkDescriptorSetAllocateInfo ask{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  ask.descriptorPool = pool, ask.descriptorSetCount = 1, ask.pSetLayouts = &set_layout;
  VkDescriptorSet s = VK_NULL_HANDLE;
  check(fn.vkAllocateDescriptorSets(g_device.handle, &ask, &s), "a set for a target read in place");
  const VkDescriptorImageInfo image{VK_NULL_HANDLE, named.view, kGeneral};
  VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
  w.dstSet = s, w.descriptorCount = 1, w.descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, w.pImageInfo = &image;
  fn.vkUpdateDescriptorSets(g_device.handle, 1, &w, 0, nullptr);
  VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  begin.renderPass = pass, begin.framebuffer = framebuffer, begin.renderArea.extent = {64, 64};
  fn.vkCmdBeginRenderPass(g_cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
  fn.vkCmdBindPipeline(g_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
  fn.vkCmdBindDescriptorSets(g_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &s, 0, nullptr);
  for (uint32_t k = 0; k < draws; ++k) fn.vkCmdDraw(g_cmd, 3, 1, 0, 0);
  fn.vkCmdEndRenderPass(g_cmd);
}

VkImageView view_of(const Picture& p, VkFormat format, VkImageViewType type) {
  VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  info.image = p.image.handle, info.viewType = type, info.format = format, info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  VkImageView out = VK_NULL_HANDLE;
  check(g_device.fn.vkCreateImageView(g_device.handle, &info, nullptr, &out), "another view");
  return out;
}
VkPipelineLayout layout_with(VkDescriptorSetLayout set, uint32_t push) {
  const VkPushConstantRange range{VK_SHADER_STAGE_VERTEX_BIT, 0, push};
  VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  info.setLayoutCount = set ? 1 : 0, info.pSetLayouts = &set, info.pushConstantRangeCount = push ? 1 : 0, info.pPushConstantRanges = &range;
  VkPipelineLayout out = VK_NULL_HANDLE;
  check(g_device.fn.vkCreatePipelineLayout(g_device.handle, &info, nullptr, &out), "another pipeline layout");
  return out;
}
// A draw with a pipeline of its own into a new picture, with a set that is right and bound with `layout`.
void draw_with(VkPipeline pipeline, VkPipelineLayout layout = VK_NULL_HANDLE, bool states = false) {
  const VkPipeline was = g_draw;
  const VkPipelineLayout was_layout = g_pipeline_layout;
  const Picture read = picture("something to read"), out = storage(), into = picture("a target");
  filled(read, kRead, kPixel, VK_ACCESS_SHADER_READ_BIT);
  barrier(into, kNone, kDraw, kTop, 0, kTarget, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
  const VkDescriptorSet s = set(read, kRead, out);
  if (states) {
    const VkViewport viewport{0, 0, 64, 64, 0, 1};
    const VkRect2D scissor{{0, 0}, {64, 64}};
    g_device.fn.vkCmdSetViewport(g_cmd, 0, 1, &viewport), g_device.fn.vkCmdSetScissor(g_cmd, 0, 1, &scissor);
  }
  g_draw = pipeline;
  if (layout) g_pipeline_layout = layout;
  draw(into, VK_ATTACHMENT_LOAD_OP_CLEAR, s);
  g_draw = was, g_pipeline_layout = was_layout;
}

// Each of these is right: the layer must say nothing.
void all_right() {
  const Picture place = picture("right: read in place", kInPlace);
  halved(place, place, 1, kPixel | kTarget, VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | kTargetAccess);
  const Picture a = picture("right: a"), b = picture("right: b"), out = storage("right: out"), c = picture("right: c");
  filled(a, kFrom, kCopy, VK_ACCESS_TRANSFER_READ_BIT);
  barrier(b, kNone, kTo, kTop, 0, kCopy, VK_ACCESS_TRANSFER_WRITE_BIT);
  copy(a, kFrom, b);
  // Read by a compute shader and a pixel shader, written by the one, then read by both.
  barrier(b, kTo, kRead, kCopy, VK_ACCESS_TRANSFER_WRITE_BIT, kCompute | kPixel, VK_ACCESS_SHADER_READ_BIT);
  dispatch(set(b, kRead, out));
  barrier(out, kGeneral, kGeneral, kCompute, VK_ACCESS_SHADER_WRITE_BIT, kCompute | kPixel, VK_ACCESS_SHADER_READ_BIT);
  barrier(c, kNone, kDraw, kTop, 0, kTarget, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
  draw(c, VK_ATTACHMENT_LOAD_OP_CLEAR, set(out, kGeneral, b));
  // Drawn into again with what is in it, then with a render pass, then written by a copy.
  barrier(c, kDraw, kDraw, kTarget, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, kTarget,
          VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
  draw(c, VK_ATTACHMENT_LOAD_OP_LOAD, set(b, kRead, out));
  barrier(c, kDraw, kTo, kTarget, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, kCopy, VK_ACCESS_TRANSFER_WRITE_BIT);
  clear(c);
  draw_pass(c, kTo, kFrom);
  copy(c, kFrom, target());
  // Reads need no barrier among each other; a write after them needs an order alone, no access.
  barrier(b, kRead, kTo, kCompute | kPixel, 0, kCopy, VK_ACCESS_TRANSFER_WRITE_BIT);
  clear(b);
  // A layout taken from UNDEFINED before the whole picture is written again: what was in it may go.
  barrier(b, kNone, kTo, kCopy, VK_ACCESS_TRANSFER_WRITE_BIT, kCopy, VK_ACCESS_TRANSFER_WRITE_BIT);
  clear(b);
  // Buffers: filled, read by a shader that writes two places of another, which is copied and read as indices.
  const Buffer from = buffer("right: from"), to = buffer("right: to"), last = buffer("right: last");
  fill(from), fill(last);
  barrier(kCopy, VK_ACCESS_TRANSFER_WRITE_BIT, kCompute, VK_ACCESS_SHADER_READ_BIT, &from);
  const VkDescriptorSet s = words(from, to);
  dispatch_words(s, 0);
  dispatch_words(s, 1024);
  barrier(kCompute, VK_ACCESS_SHADER_WRITE_BIT, kCopy | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_INDEX_READ_BIT);
  barrier(kCopy, VK_ACCESS_TRANSFER_WRITE_BIT, kCopy, VK_ACCESS_TRANSFER_WRITE_BIT, &last);
  copy(to, last);
  const Picture d = picture("right: d"), e = picture("right: e");
  filled(e, kRead, kPixel, VK_ACCESS_SHADER_READ_BIT);
  barrier(d, kNone, kDraw, kTop, 0, kTarget, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
  draw(d, VK_ATTACHMENT_LOAD_OP_CLEAR, set(e, kRead, out), VK_ATTACHMENT_STORE_OP_STORE, &to);
  // Written again after an order alone.
  barrier(kCompute | kCopy | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0, kCopy, 0);
  fill(from), fill(to);
  // States that were set before the pipeline came, and shaders that give and take a color.
  draw_with(graphics({.dynamic = true}), VK_NULL_HANDLE, true);
  draw_with(graphics({.vertex = "gives.vert", .pixel = "takes.frag"}));
  // A dispatch reads its counts before it runs: who waits for the compute shader has waited for that as well.
  const Buffer counts = buffer("right: counts"), more = buffer("right: more");
  dispatch_counted(words(from, more), counts);
  barrier(kCompute, VK_ACCESS_SHADER_WRITE_BIT, kCompute, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
  dispatch_words(words(more, counts), 0);
  // Many barriers between copies before the one for the shader, as a buffer that grows page by page gets them.
  const Buffer pages = buffer("right: pages");
  fill(pages);
  for (int i = 0; i < 20; ++i)
    barrier(kCopy, VK_ACCESS_TRANSFER_WRITE_BIT, kCopy | kCompute, VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT);
  barrier(kCopy, VK_ACCESS_TRANSFER_WRITE_BIT, kCompute, VK_ACCESS_SHADER_READ_BIT);
  dispatch_words(words(pages, more), 1024);
}

template <class Run>
void fault(const char* kind, const char* name, Run run) {
  std::printf("%s\t%s\n", kind, name);
  run(name);
}
// Things that do not fit together: no picture is to blame, so the words say which one it was.
template <class Run>
void misfit(const char* words, Run run) {
  std::printf("fit\t\t%s\n", words);
  run();
}

void all_wrong() {
  fault("layout", "a copy that names another layout", [](const char* name) {
    const Picture p = picture(name);
    filled(p, kGeneral, kCopy, VK_ACCESS_TRANSFER_READ_BIT);
    copy(p, kFrom, target());
  });
  fault("layout", "a descriptor that names another layout", [](const char* name) {
    const Picture p = picture(name);
    filled(p, kGeneral, kCompute, VK_ACCESS_SHADER_READ_BIT);
    dispatch(set(p, kRead, storage()));
  });
  fault("layout", "a draw whose descriptor names another layout", [](const char* name) {
    const Picture p = picture(name), c = picture("a target");
    filled(p, kGeneral, kPixel, VK_ACCESS_SHADER_READ_BIT);
    barrier(c, kNone, kDraw, kTop, 0, kTarget, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    draw(c, VK_ATTACHMENT_LOAD_OP_CLEAR, set(p, kRead, c));
  });
  fault("layout", "a barrier from another layout", [](const char* name) {
    const Picture p = picture(name);
    filled(p, kGeneral, kCopy, VK_ACCESS_TRANSFER_READ_BIT);
    barrier(p, kRead, kFrom, kCopy, 0, kCopy, VK_ACCESS_TRANSFER_READ_BIT);
    copy(p, kFrom, target());
  });
  fault("layout", "a target in another layout", [](const char* name) {
    const Picture p = picture(name);
    filled(p, kRead, kTarget, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    draw(p, VK_ATTACHMENT_LOAD_OP_LOAD);
  });
  fault("layout", "a render pass from another layout", [](const char* name) {
    const Picture p = picture(name);
    filled(p, kGeneral, kCopy, VK_ACCESS_TRANSFER_WRITE_BIT);
    draw_pass(p, kTo, kFrom);
  });
  fault("lost", "read after a barrier from UNDEFINED", [](const char* name) {
    const Picture p = picture(name);
    filled(p, kGeneral, kCopy, VK_ACCESS_TRANSFER_READ_BIT);
    barrier(p, kNone, kFrom, kCopy, 0, kCopy, VK_ACCESS_TRANSFER_READ_BIT);
    copy(p, kFrom, target());
  });
  fault("lost", "read after a pass that did not keep it", [](const char* name) {
    const Picture p = picture(name);
    barrier(p, kNone, kDraw, kTop, 0, kTarget, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    draw(p, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_NULL_HANDLE, VK_ATTACHMENT_STORE_OP_DONT_CARE);
    barrier(p, kDraw, kFrom, kTarget, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, kCopy, VK_ACCESS_TRANSFER_READ_BIT);
    copy(p, kFrom, target());
  });
  fault("unwritten", "read and never written", [](const char* name) {
    const Picture p = picture(name);
    barrier(p, kNone, kFrom, kTop, 0, kCopy, VK_ACCESS_TRANSFER_READ_BIT);
    copy(p, kFrom, target());
  });
  fault("race", "a barrier that does not wait for the write", [](const char* name) {
    const Picture p = picture(name);
    barrier(p, kNone, kTo, kTop, 0, kCopy, VK_ACCESS_TRANSFER_WRITE_BIT);
    clear(p);
    barrier(p, kTo, kFrom, kTop, 0, kCopy, VK_ACCESS_TRANSFER_READ_BIT);
    copy(p, kFrom, target());
  });
  fault("race", "a barrier for pixel shaders and a read by a compute shader", [](const char* name) {
    const Picture p = picture(name);
    filled(p, kRead, kPixel, VK_ACCESS_SHADER_READ_BIT);
    dispatch(set(p, kRead, storage()));
  });
  fault("race", "a barrier without the write's access", [](const char* name) {
    const Picture p = storage(name), q = picture("something to read");
    filled(q, kRead, kCompute, VK_ACCESS_SHADER_READ_BIT);
    dispatch(set(q, kRead, p));
    barrier(p, kGeneral, kGeneral, kCompute, 0, kCopy, VK_ACCESS_TRANSFER_READ_BIT);
    copy(p, kGeneral, target());
  });
  fault("race", "written twice without a barrier", [](const char* name) {
    const Picture p = storage(name), q = picture("something to read");
    filled(q, kRead, kCompute, VK_ACCESS_SHADER_READ_BIT);
    dispatch(set(q, kRead, p));
    dispatch(set(q, kRead, p));
  });
  fault("race", "written while it may still be read", [](const char* name) {
    const Picture p = picture(name);
    filled(p, kRead, kCompute, VK_ACCESS_SHADER_READ_BIT);
    dispatch(set(p, kRead, storage()));
    barrier(p, kRead, kTo, kTop, 0, kCopy, VK_ACCESS_TRANSFER_WRITE_BIT);
    clear(p);
  });
  fault("targets", "drawn into by two passes without a barrier", [](const char* name) {
    const Picture p = picture(name);
    barrier(p, kNone, kDraw, kTop, 0, kTarget, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    draw(p, VK_ATTACHMENT_LOAD_OP_CLEAR);
    draw(p, VK_ATTACHMENT_LOAD_OP_LOAD);
  });
  fault("usage", "copied from and not made for it", [](const char* name) {
    const Picture p = picture(name, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    filled(p, kGeneral, kCopy, VK_ACCESS_TRANSFER_READ_BIT);
    copy(p, kGeneral, target());
  });
  fault("gone", "read through a view that is gone", [](const char* name) {
    const Picture p = picture(name);
    filled(p, kRead, kCompute, VK_ACCESS_SHADER_READ_BIT);
    const VkDescriptorSet s = set(p, kRead, storage());
    g_device.fn.vkDestroyImageView(g_device.handle, p.view, nullptr);
    dispatch(s);
  });
  fault("race", "a buffer read by a shader without a barrier", [](const char* name) {
    const Buffer b = buffer(name);
    fill(b);
    dispatch_words(words(b, buffer("a target")), 0);
  });
  fault("race", "a buffer whose barrier is for another reader", [](const char* name) {
    const Buffer b = buffer(name);
    const Picture p = picture("something to read"), c = picture("a target");
    fill(b);
    barrier(kCopy, VK_ACCESS_TRANSFER_WRITE_BIT, kCompute, VK_ACCESS_SHADER_READ_BIT, &b);
    filled(p, kRead, kPixel, VK_ACCESS_SHADER_READ_BIT);
    barrier(c, kNone, kDraw, kTop, 0, kTarget, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    draw(c, VK_ATTACHMENT_LOAD_OP_CLEAR, set(p, kRead, c), VK_ATTACHMENT_STORE_OP_STORE, &b);
  });
  fault("race", "a place of a buffer written twice", [](const char* name) {
    const Buffer from = buffer("something to read"), b = buffer(name);
    fill(from);
    barrier(kCopy, VK_ACCESS_TRANSFER_WRITE_BIT, kCompute, VK_ACCESS_SHADER_READ_BIT, &from);
    const VkDescriptorSet s = words(from, b);
    dispatch_words(s, 0);
    dispatch_words(s, 256);
  });
  fault("race", "the counts of a dispatch written while they may still be read", [](const char* name) {
    const Buffer from = buffer("something to read"), counts = buffer(name);
    fill(from);
    dispatch_counted(words(from, buffer("a target")), counts);
    dispatch_words(words(from, counts), 0);
  });
  fault("race", "a buffer written while it may still be read", [](const char* name) {
    const Buffer b = buffer(name);
    fill(b);
    barrier(kCopy, VK_ACCESS_TRANSFER_WRITE_BIT, kCompute, VK_ACCESS_SHADER_READ_BIT, &b);
    dispatch_words(words(b, buffer("a target")), 0);
    barrier(kTop, 0, kCopy, VK_ACCESS_TRANSFER_WRITE_BIT);
    fill(b);
  });
  fault("usage", "a buffer copied from and not made for it", [](const char* name) {
    copy(buffer(name, VK_BUFFER_USAGE_TRANSFER_DST_BIT), buffer("a target"));
  });
  fault("range", "a descriptor past the end of its buffer", [](const char* name) {
    const Buffer from = buffer("something to read");
    fill(from);
    barrier(kCopy, VK_ACCESS_TRANSFER_WRITE_BIT, kCompute, VK_ACCESS_SHADER_READ_BIT, &from);
    dispatch_words(words(from, buffer(name)), 3840);  // it writes 256 bytes, the last ones, but names 1024
  });
  fault("gone", "a buffer that is gone", [](const char* name) {
    const Buffer from = buffer("something to read"), b = buffer(name);
    fill(from);
    barrier(kCopy, VK_ACCESS_TRANSFER_WRITE_BIT, kCompute, VK_ACCESS_SHADER_READ_BIT, &from);
    const VkDescriptorSet s = words(from, b);
    g_device.fn.vkDestroyBuffer(g_device.handle, b.handle, nullptr);
    dispatch_words(s, 0);
  });
  fault("limit", "", [](const char*) {
    const VkDescriptorSetLayoutBinding nine{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 9, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = 1, info.pBindings = &nine;
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    check(g_device.fn.vkCreateDescriptorSetLayout(g_device.handle, &info, nullptr, &layout), "a layout of nine");
    VkPipelineLayoutCreateInfo whole{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    whole.setLayoutCount = 1, whole.pSetLayouts = &layout;
    VkPipelineLayout out = VK_NULL_HANDLE;
    check(g_device.fn.vkCreatePipelineLayout(g_device.handle, &whole, nullptr, &out), "a pipeline layout of nine");
  });
  {
    // This PC's driver would give it. The layer refuses, as others do.
    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2};
    VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    info.maxSets = 2, info.poolSizeCount = 1, info.pPoolSizes = &size;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    check(g_device.fn.vkCreateDescriptorPool(g_device.handle, &info, nullptr, &pool), "a small pool");
    VkDescriptorSetAllocateInfo ask{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ask.descriptorPool = pool, ask.descriptorSetCount = 1, ask.pSetLayouts = &g_layout;  // a storage picture, too
    VkDescriptorSet s = VK_NULL_HANDLE;
    check(g_device.fn.vkAllocateDescriptorSets(g_device.handle, &ask, &s) == VK_ERROR_OUT_OF_POOL_MEMORY, "a pool that is empty refuses");
  }
  fault("load", "a pass that loads a target nobody has written", [](const char* name) {
    const Picture p = picture("something to read"), c = picture(name);
    filled(p, kRead, kPixel, VK_ACCESS_SHADER_READ_BIT);
    barrier(c, kNone, kDraw, kTop, 0, kTarget, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    draw(c, VK_ATTACHMENT_LOAD_OP_LOAD, set(p, kRead, c));
  });
  fault("place", "", [](const char*) {
    const Picture p = picture("a target");
    barrier(p, kNone, kTo, kTop, 0, kCopy, VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT);
  });
  fault("feature", "", [](const char*) { shader("without_format.comp"); });
  fault("race", "read in place before the barrier lets the shader see it", [](const char* name) {
    const Picture p = picture(name, kInPlace);
    halved(p, p, 1, kTarget, kTargetAccess);
  });
  fault("race", "read in place behind another draw of the same pass", [](const char* name) {
    const Picture p = picture(name, kInPlace);
    halved(p, p, 2, kPixel | kTarget, VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | kTargetAccess);
  });
  fault("fit", "read in place and no target of its pass", [](const char* name) {
    const Picture p = picture("a target", kInPlace), other = picture(name, kInPlace);
    halved(p, other, 1, kPixel | kTarget, VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | kTargetAccess);
  });

  misfit("a pixel shader reads location 0, and the stage before it does not give it", [] { graphics({.pixel = "takes.frag"}); });
  misfit("a pixel shader reads 4 components at location 1, and the stage before it gives 2",
         [] { graphics({.vertex = "gives.vert", .pixel = "takes_more.frag"}); });
  misfit("a pixel shader reads whole numbers at location 0, and the stage before it gives floats",
         [] { graphics({.vertex = "gives.vert", .pixel = "takes_whole.frag"}); });
  misfit("color target 0 (format 37) is written, and no shader gives it a color", [] { graphics({.pixel = "nothing.frag"}); });
  misfit("color target 0 (format 37) gets whole numbers from the shader", [] { graphics({.pixel = "whole.frag"}); });
  misfit("nobody has set the viewport", [] {
    std::printf("fit\t\tnobody has set the scissor\n");
    const VkPipeline p = graphics({.dynamic = true});
    draw_with(graphics({}));  // it brings its own viewport: what was set before does not count any more
    draw_with(p);
  });
  misfit("a pipeline for color target 0 of format 44 in a pass with format 37", [] { draw_with(graphics({.format = VK_FORMAT_B8G8R8A8_UNORM})); });
  misfit("set 0 was bound with a layout that is not the pipeline's", [] { draw_with(g_draw, layout_with(g_layout, 16)); });
  misfit("stage 0x10 reads push constants, and the layout gives it none", [] { graphics({.pixel = "push.frag", .layout = layout_with(g_layout, 16)}); });
  misfit("a shader (stage 0x10) uses set 0 binding 0, which the pipeline's layout has not", [] { graphics({.layout = layout_with(VK_NULL_HANDLE, 0)}); });
  misfit("set 0 binding 0 is used by stage 0x10, and the layout gives it to 0x20 alone", [] {
    const VkDescriptorSetLayoutBinding one{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = 1, info.pBindings = &one;
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    check(g_device.fn.vkCreateDescriptorSetLayout(g_device.handle, &info, nullptr, &layout), "a layout for one stage");
    graphics({.layout = layout_with(layout, 0)});
  });
  misfit("set 0 binding 0 is a picture with its sampler in a shader and a descriptor of type 7 in the layout",
         [] { graphics({.layout = layout_with(g_buffer_layout, 0)}); });
  fault("fit", "a view of another format", [](const char* name) { view_of(picture(name), VK_FORMAT_R8G8B8A8_UINT, VK_IMAGE_VIEW_TYPE_2D); });
  fault("fit", "read as another kind of view", [](const char* name) {
    Picture p = picture(name);
    filled(p, kRead, kCompute, VK_ACCESS_SHADER_READ_BIT);
    p.view = view_of(p, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_VIEW_TYPE_2D_ARRAY);
    dispatch(set(p, kRead, storage()));
  });
}

}  // namespace

// The first texel of a picture that came from UNDEFINED and was not written, as its bits.
uint32_t left_in(VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect) {
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D, info.format = format, info.extent = {64, 64, 1};
  info.mipLevels = info.arrayLayers = 1, info.samples = VK_SAMPLE_COUNT_1_BIT, info.usage = usage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  Picture p;
  Buffer words;
  check(g_memory.make_image(info, MemoryUse::kDevice, p.image), "an image");
  check(g_memory.make_buffer(64 * 64 * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::kReadback, words), "a buffer to read");
  g_cmd = g_pool.begin();
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.oldLayout = kNone, b.newLayout = kFrom, b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = p.image.handle, b.subresourceRange = {aspect, 0, 1, 0, 1};
  g_device.fn.vkCmdPipelineBarrier(g_cmd, kTop, kCopy, 0, 0, nullptr, 0, nullptr, 1, &b);
  VkBufferImageCopy r{};
  r.imageSubresource = {aspect, 0, 0, 1}, r.imageExtent = info.extent;
  g_device.fn.vkCmdCopyImageToBuffer(g_cmd, p.image.handle, kFrom, words.handle, 1, &r);
  const uint64_t point = g_pool.submit(g_cmd);
  check(point != 0 && g_device.graphics.wait(point, UINT64_MAX), "a submit");
  g_memory.invalidate(words.memory);
  uint32_t out = 0;
  std::memcpy(&out, words.memory.mapped, sizeof(out));
  return out;
}

int main(int argc, char** argv) {
  check(argc == 2 || argc == 3, "the command line");
  g_folder = argv[1];
  std::string error;
  InstanceConfig config;
  config.surfaces = false, config.debug_utils = true;
  if (!g_instance.create(config, &error) || !g_device.create(g_instance, {}, &error)) {
    std::fprintf(stderr, "faults: %s\n", error.c_str());
    return 2;
  }
  check(g_memory.create(g_device) && g_pool.create(g_device, g_device.graphics), "memory and commands");
  if (argc == 3) {
    const VkImageUsageFlags target = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, depth = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    std::printf("%08x %08x %08x\n", left_in(VK_FORMAT_R8G8B8A8_UNORM, target, VK_IMAGE_ASPECT_COLOR_BIT),
                left_in(VK_FORMAT_R32_SFLOAT, target, VK_IMAGE_ASPECT_COLOR_BIT), left_in(VK_FORMAT_D32_SFLOAT, depth, VK_IMAGE_ASPECT_DEPTH_BIT));
    return 0;
  }
  make_pipelines();
  const Buffer again = buffer("right: written again once the card has ended the first");
  for (const auto run : {&all_right, &all_wrong}) {
    g_cmd = g_pool.begin();
    run();
    fill(again);
    const uint64_t point = g_pool.submit(g_cmd);
    check(point != 0 && g_device.graphics.wait(point, UINT64_MAX), "a submit");
  }
  g_device.wait_idle();
  std::fflush(stdout);
  // Nothing is given back one by one: the program ends here.
  g_device.fn.vkDestroyDevice(g_device.handle, nullptr);
  std::_Exit(0);
}
