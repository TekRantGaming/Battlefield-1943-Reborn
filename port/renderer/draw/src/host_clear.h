// ClearF on the host (task T-0041, item 5 of docs/renderer-draw.md "What is left", the clear half): the plan of
// clear.cpp recorded as Vulkan clears of the host targets.
//
// Each clear of the plan clears its rectangle of one color target, or of the depth target's depth and stencil, as
// NativeXRenderer does (its renderer.cpp, ClipToTarget and HostRect): the rectangle in guest pixels is clipped to
// the target's guest size, then each edge is taken to host pixels by the target's scale, so rectangles that touch
// in guest pixels touch on the host. A clear of a whole target waits for the next pass into it (Targets::clear_later).
// Any other is a render pass of its own with one attachment, cleared inside it by vkCmdClearAttachments. A clear under
// predicated tiling (a ClearF between BeginTiling and EndTiling) is done only when the targets hold the pass's whole
// picture (`tiled`): each of its rectangles is a part of one tile in screen pixels, and the host target holds every tile,
// so it is cleared there as it is. Otherwise it is counted and not done.
// A target with a host MSAA twin (task T-0222, targets.h) has the same rectangle of its twin cleared after it, in
// every sample; a whole target cleared leaves the two alike.
//
// Threads: one thread at a time, with the Targets.
#pragma once
#include <cstdint>

#include "clear.h"
#include "targets.h"

namespace bf::render::draw {

// The host targets of the surfaces bound when ClearF ran: the four color targets, then the depth target. nullptr
// where none is bound or the surface has no host target.
struct ClearTargets {
  Target* colors[4] = {};
  Target* depth = nullptr;
};

struct ClearCounts {
  uint32_t cleared = 0;     // attachments cleared
  uint32_t empty = 0;       // rectangles empty once clipped to their target
  uint32_t no_target = 0;   // clears of a target that has no host target
  uint32_t predicated = 0;  // clears under predicated tiling not done (without `tiled`)
};

// The host rectangle of a guest rectangle on a target: clipped to its guest size, then scaled. False when empty.
bool host_clear_rect(const Target& target, const ClearRect& guest, VkRect2D& out);
// Whether the guest rectangle, clipped to the target's guest size, is all of it (NativeXRenderer's ClipToTarget).
bool clear_covers_target(const Target& target, const ClearRect& guest);

// Which of a plan's clears are recorded: all, the colors first and then the depth and stencil (NativeXRenderer's
// ExecuteClear), or one of the two alone, for a caller that does something between them (HostSession's hook). The
// clears under predicated tiling that are not done are counted with the colors.
enum class ClearPart : uint8_t { kAll, kColors, kDepth };

// Records the plan's clears into `cmd`, outside a render pass, but those that wait in their targets.
// `tiled`: the targets hold the whole picture of a tiled pass, so predicated clears are done.
ClearCounts record_clear(VkCommandBuffer cmd, backend::Device& device, Targets& targets, const ClearPlan& plan,
                         const ClearTargets& bound, bool tiled = false, ClearPart part = ClearPart::kAll);
// Whether the plan clears a depth target's depth (not its stencil alone), as record_clear would with these arguments.
bool clears_depth(const ClearPlan& plan, const ClearTargets& bound, bool tiled = false);
void add(ClearCounts& to, const ClearCounts& more);

}  // namespace bf::render::draw
