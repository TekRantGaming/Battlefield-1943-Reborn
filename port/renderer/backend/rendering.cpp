#include "rendering.h"

#include "backend.h"

#include <algorithm>
#include <array>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace bf::render::backend {
namespace {

constexpr uint32_t kTargets = 8;

struct PassKey {
  uint32_t count = 0;
  std::array<VkFormat, kTargets> formats{};
  std::array<VkAttachmentLoadOp, kTargets> loads{};
  std::array<VkAttachmentStoreOp, kTargets> stores{};
  auto operator<=>(const PassKey&) const = default;
};

struct FrameKey {
  VkRenderPass pass = VK_NULL_HANDLE;
  std::array<VkImageView, kTargets> views{};
  uint32_t width = 0, height = 0, layers = 1;
  auto operator<=>(const FrameKey&) const = default;
};

// Of one device.
struct Rendering {
  VkDevice device = VK_NULL_HANDLE;
  Functions real;
  std::map<PassKey, VkRenderPass> passes;
  std::map<FrameKey, VkFramebuffer> frames;

  VkRenderPass pass(const PassKey& key);
  VkFramebuffer frame(const FrameKey& key);
};

struct View {
  Rendering* of;
  VkFormat format;
};

std::mutex g_lock;
std::map<VkDevice, std::unique_ptr<Rendering>> g_devices;
std::unordered_map<VkImageView, View> g_views;
std::unordered_map<VkCommandBuffer, Rendering*> g_inside;

VkRenderPass Rendering::pass(const PassKey& key) {
  if (const auto at = passes.find(key); at != passes.end()) return at->second;
  std::array<VkAttachmentDescription, kTargets> targets{};
  std::array<VkAttachmentReference, kTargets> places{};
  for (uint32_t i = 0; i < key.count; ++i) {
    targets[i].format = key.formats[i];
    targets[i].samples = VK_SAMPLE_COUNT_1_BIT;
    targets[i].loadOp = key.loads[i];
    targets[i].storeOp = key.stores[i];
    targets[i].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    targets[i].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    targets[i].initialLayout = targets[i].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    places[i] = {key.formats[i] ? i : VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  }
  VkSubpassDescription subpass{};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.colorAttachmentCount = key.count;
  subpass.pColorAttachments = places.data();
  VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
  info.attachmentCount = key.count;
  info.pAttachments = targets.data();
  info.subpassCount = 1;
  info.pSubpasses = &subpass;
  VkRenderPass made = VK_NULL_HANDLE;
  if (real.vkCreateRenderPass(device, &info, nullptr, &made) != VK_SUCCESS) return VK_NULL_HANDLE;
  passes[key] = made;
  return made;
}

VkFramebuffer Rendering::frame(const FrameKey& key) {
  if (const auto at = frames.find(key); at != frames.end()) return at->second;
  VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
  info.renderPass = key.pass;
  info.pAttachments = key.views.data();
  while (info.attachmentCount < kTargets && key.views[info.attachmentCount]) ++info.attachmentCount;
  info.width = key.width;
  info.height = key.height;
  info.layers = key.layers;
  VkFramebuffer made = VK_NULL_HANDLE;
  if (real.vkCreateFramebuffer(device, &info, nullptr, &made) != VK_SUCCESS) return VK_NULL_HANDLE;
  frames[key] = made;
  return made;
}

Rendering* rendering_of(VkDevice device) {
  const auto at = g_devices.find(device);
  return at == g_devices.end() ? nullptr : at->second.get();
}

VkResult VKAPI_CALL create_view(VkDevice device, const VkImageViewCreateInfo* info,
                                const VkAllocationCallbacks* callbacks, VkImageView* out) {
  std::lock_guard<std::mutex> hold(g_lock);
  Rendering* const r = rendering_of(device);
  const VkResult made = r->real.vkCreateImageView(device, info, callbacks, out);
  if (made == VK_SUCCESS && (info->subresourceRange.aspectMask & VK_IMAGE_ASPECT_COLOR_BIT))
    g_views[*out] = {r, info->format};
  return made;
}

// A view goes when no work on the card uses it any more, and its framebuffers with it.
void VKAPI_CALL destroy_view(VkDevice device, VkImageView view, const VkAllocationCallbacks* callbacks) {
  std::lock_guard<std::mutex> hold(g_lock);
  Rendering* const r = rendering_of(device);
  if (view && g_views.erase(view)) {
    std::erase_if(r->frames, [&](const auto& one) {
      const auto& views = one.first.views;
      if (std::find(views.begin(), views.end(), view) == views.end()) return false;
      r->real.vkDestroyFramebuffer(device, one.second, nullptr);
      return true;
    });
  }
  r->real.vkDestroyImageView(device, view, callbacks);
}

VkResult VKAPI_CALL create_pipelines(VkDevice device, VkPipelineCache cache, uint32_t count,
                                     const VkGraphicsPipelineCreateInfo* infos, const VkAllocationCallbacks* callbacks,
                                     VkPipeline* out) {
  std::vector<VkGraphicsPipelineCreateInfo> list(infos, infos + count);
  PFN_vkCreateGraphicsPipelines create = nullptr;
  {
    std::lock_guard<std::mutex> hold(g_lock);
    Rendering* const r = rendering_of(device);
    create = r->real.vkCreateGraphicsPipelines;
    for (VkGraphicsPipelineCreateInfo& info : list) {
      const auto* const asked = static_cast<const VkPipelineRenderingCreateInfo*>(info.pNext);
      if (info.renderPass || !asked || asked->sType != VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO) continue;
      if (asked->colorAttachmentCount > kTargets || asked->depthAttachmentFormat || asked->stencilAttachmentFormat)
        return VK_ERROR_FEATURE_NOT_PRESENT;
      PassKey key;  // a pass is as good as another one with the same formats
      key.count = asked->colorAttachmentCount;
      for (uint32_t i = 0; i < key.count; ++i) key.formats[i] = asked->pColorAttachmentFormats[i];
      info.renderPass = r->pass(key);
      info.subpass = 0;
      info.pNext = asked->pNext;
      if (!info.renderPass) return VK_ERROR_INITIALIZATION_FAILED;
    }
  }
  return create(device, cache, count, list.data(), callbacks, out);
}

void VKAPI_CALL begin_rendering(VkCommandBuffer cmd, const VkRenderingInfo* info) {
  std::lock_guard<std::mutex> hold(g_lock);
  PassKey key;
  FrameKey frame;
  std::array<VkClearValue, kTargets> clear{};
  Rendering* r = nullptr;
  key.count = std::min(info->colorAttachmentCount, kTargets);
  for (uint32_t i = 0; i < key.count; ++i) {
    const VkRenderingAttachmentInfo& a = info->pColorAttachments[i];
    const auto at = g_views.find(a.imageView);
    if (at == g_views.end()) return log(2, "a render target that nobody knows (rendering.cpp)");
    r = at->second.of;
    key.formats[i] = at->second.format;
    key.loads[i] = a.loadOp;
    key.stores[i] = a.storeOp;
    frame.views[i] = a.imageView;
    clear[i] = a.clearValue;
  }
  if (!r) return log(2, "a rendering without a colour target (rendering.cpp)");
  frame.pass = r->pass(key);
  frame.width = uint32_t(info->renderArea.offset.x) + info->renderArea.extent.width;
  frame.height = uint32_t(info->renderArea.offset.y) + info->renderArea.extent.height;
  frame.layers = std::max(info->layerCount, 1u);
  VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  begin.renderPass = frame.pass;
  begin.framebuffer = frame.pass ? r->frame(frame) : VK_NULL_HANDLE;
  if (!begin.framebuffer) return log(2, "a render pass could not be made (rendering.cpp)");
  begin.renderArea = info->renderArea;
  begin.clearValueCount = key.count;
  begin.pClearValues = clear.data();
  r->real.vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
  g_inside[cmd] = r;
}

void VKAPI_CALL end_rendering_pass(VkCommandBuffer cmd) {
  std::lock_guard<std::mutex> hold(g_lock);
  const auto at = g_inside.find(cmd);
  if (at == g_inside.end()) return;
  at->second->real.vkCmdEndRenderPass(cmd);
  g_inside.erase(at);
}

}  // namespace

void emulate_rendering(VkDevice device, Functions& fn) {
  std::lock_guard<std::mutex> hold(g_lock);
  auto made = std::make_unique<Rendering>();
  made->device = device;
  made->real = fn;
  g_devices[device] = std::move(made);
  fn.vkCreateImageView = create_view;
  fn.vkDestroyImageView = destroy_view;
  fn.vkCreateGraphicsPipelines = create_pipelines;
  fn.vkCmdBeginRendering = begin_rendering;
  fn.vkCmdEndRendering = end_rendering_pass;
}

void end_rendering(VkDevice device) {
  std::lock_guard<std::mutex> hold(g_lock);
  const auto at = g_devices.find(device);
  if (at == g_devices.end()) return;
  Rendering& r = *at->second;
  for (const auto& [key, frame] : r.frames) r.real.vkDestroyFramebuffer(device, frame, nullptr);
  for (const auto& [key, pass] : r.passes) r.real.vkDestroyRenderPass(device, pass, nullptr);
  std::erase_if(g_views, [&](const auto& one) { return one.second.of == &r; });
  std::erase_if(g_inside, [&](const auto& one) { return one.second == &r; });
  g_devices.erase(at);
}

}  // namespace bf::render::backend
