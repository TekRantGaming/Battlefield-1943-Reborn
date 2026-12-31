// ClearF on the host (task T-0041). host_clear.h says what is done and where the rules come from.
#include "host_clear.h"

#include <algorithm>

namespace bf::render::draw {

bool host_clear_rect(const Target& target, const ClearRect& guest, VkRect2D& out) {
  // NativeXRenderer's ClipToTarget: inside the guest size, the far edges never before the near ones.
  const int32_t gw = int32_t(target.guest_width), gh = int32_t(target.guest_height);
  const int32_t x1 = std::clamp(guest.x1, 0, gw), y1 = std::clamp(guest.y1, 0, gh);
  const int32_t x2 = std::clamp(guest.x2, x1, gw), y2 = std::clamp(guest.y2, y1, gh);
  if (x2 == x1 || y2 == y1) return false;
  // Its HostRect: each edge at the target's scale.
  const int32_t hx1 = target.scale.host_x(x1), hy1 = target.scale.host_y(y1);
  const int32_t hx2 = std::min(target.scale.host_x(x2), int32_t(target.width));
  const int32_t hy2 = std::min(target.scale.host_y(y2), int32_t(target.height));
  if (hx2 <= hx1 || hy2 <= hy1) return false;
  out.offset = {hx1, hy1};
  out.extent = {uint32_t(hx2 - hx1), uint32_t(hy2 - hy1)};
  return true;
}

bool clear_covers_target(const Target& target, const ClearRect& guest) {
  // NativeXRenderer's ClipToTarget: the rectangle clipped to the guest size is all of it.
  const int32_t gw = int32_t(target.guest_width), gh = int32_t(target.guest_height);
  const int32_t x1 = std::clamp(guest.x1, 0, gw), y1 = std::clamp(guest.y1, 0, gh);
  const int32_t x2 = std::clamp(guest.x2, x1, gw), y2 = std::clamp(guest.y2, y1, gh);
  return x1 == 0 && y1 == 0 && x2 == gw && y2 == gh;
}

bool clears_depth(const ClearPlan& plan, const ClearTargets& bound, bool tiled) {
  if (!bound.depth || !bound.depth->depth) return false;
  for (const ClearOp& op : plan.ops) {
    if (op.depth && (tiled || !op.predicated)) return true;
  }
  return false;
}

void add(ClearCounts& to, const ClearCounts& more) {
  to.cleared += more.cleared;
  to.empty += more.empty;
  to.no_target += more.no_target;
  to.predicated += more.predicated;
}

ClearCounts record_clear(VkCommandBuffer cmd, backend::Device& device, Targets& targets, const ClearPlan& plan,
                         const ClearTargets& bound, bool tiled, ClearPart part) {
  ClearCounts counts;
  const auto& fn = device.fn;
  // One attachment in a render pass of its own.
  auto clear = [&](Target& target, const ClearRect& guest, VkImageAspectFlags aspects) {
    VkRect2D rect;
    if (!host_clear_rect(target, guest, rect)) {
      ++counts.empty;
      return;
    }
    Target* colors[4] = {};
    if (!target.depth) colors[0] = &target;
    VkClearAttachment attachment{};
    attachment.aspectMask = aspects;
    attachment.colorAttachment = 0;
    if (aspects & VK_IMAGE_ASPECT_COLOR_BIT) {
      for (int k = 0; k < 4; ++k) attachment.clearValue.color.float32[k] = plan.color[k];
    } else {
      attachment.clearValue.depthStencil = {plan.z, plan.stencil};
    }
    if (!rect.offset.x && !rect.offset.y && rect.extent.width == target.width && rect.extent.height == target.height &&
        targets.clear_later(target, aspects, attachment.clearValue)) {
      ++counts.cleared;
      return;
    }
    // The image, then a host MSAA twin (task T-0222) the same way: NativeXRenderer's ClearColorRect and
    // ClearDepthStencilRect clear both.
    const uint32_t images = target.msaa ? 2 : 1;
    for (uint32_t i = 0; i < images; ++i) {
      if (i == 0) {
        targets.use(cmd, target, TargetUse::kAttachment);
      } else {
        targets.use(cmd, target, target.msaa, TargetUse::kAttachment);
      }
      const Targets::Pass pass =
          targets.pass(colors, target.depth ? &target : nullptr, i == 0 ? 1 : target.msaa_samples);
      if (!pass.pass) {
        if (i == 0) ++counts.no_target;
        return;
      }
      VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
      begin.renderPass = pass.pass;
      begin.framebuffer = pass.framebuffer;
      begin.renderArea.extent = {pass.width, pass.height};
      fn.vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
      const VkClearRect clear_rect{rect, 0, 1};
      fn.vkCmdClearAttachments(cmd, 1, &attachment, 1, &clear_rect);
      fn.vkCmdEndRenderPass(cmd);
      if (i == 0) ++counts.cleared;
    }
    Targets::msaa_cleared(target, clear_covers_target(target, guest), (aspects & VK_IMAGE_ASPECT_DEPTH_BIT) != 0);
  };
  if (part != ClearPart::kDepth) {
    for (const ClearOp& op : plan.ops) {
      if (op.predicated && !tiled) {
        ++counts.predicated;
        continue;
      }
      if (op.color && op.target >= 0 && op.target < 4) {
        if (Target* target = bound.colors[op.target]) {
          clear(*target, op.rect, VK_IMAGE_ASPECT_COLOR_BIT);
        } else {
          ++counts.no_target;
        }
      }
    }
  }
  if (part == ClearPart::kColors) return counts;
  for (const ClearOp& op : plan.ops) {
    if (op.predicated && !tiled) continue;
    if (op.depth || op.stencil) {
      if (Target* target = bound.depth; target && target->depth) {
        const VkImageAspectFlags aspects = (op.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : 0u) |
                                           (op.stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0u);
        clear(*target, op.rect, aspects);
      } else {
        ++counts.no_target;
      }
    }
  }
  return counts;
}

}  // namespace bf::render::draw
