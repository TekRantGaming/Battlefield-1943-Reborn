// A small checking layer of our own for Vulkan, for tests (run.py beside it builds it and switches it on). The card of this
// PC ignores the layout of a picture and forgives a missing barrier; other cards do not, and Khronos' own validation layer
// is not on this PC. The layer sits between a program and the driver, notes what each command does with each part of each
// picture and buffer, goes over the command buffers in the order in which they are submitted, and writes down
//
//   layout     a picture that is not in the layout which a command, a descriptor or a barrier names
//   lost       a picture that is read after a barrier from UNDEFINED or a pass that does not keep it: a card may drop it
//   unwritten  a picture that is read and was never written
//   load       a pass that asks for the contents of a target that has none: garbage where it does not draw over all of it
//   race       a write and a later read or write, or a read and a later write, with no barrier for them in between
//   targets    a render target drawn into again by another pass without a barrier: cards keep the order, Vulkan does not say so
//   usage      a picture or a buffer used for what it was not made for
//   range      a descriptor, an index or a copy that reaches past the end of its buffer
//   gone       a picture, a view of it or a buffer that was destroyed before the command ran
//   feature    a shader, a pipeline or a sampler that needs a feature which the device was not asked for
//   fit        a pipeline that does not fit its shaders, its layout, the sets that are bound or the targets of the pass, a
//              state that nobody has set, a view of another format or another kind than its picture or its shader allows
//   place      a command that must not be inside a render pass, or a barrier whose access none of its stages can make
//   limit      more of something than other makers' cards allow
// A pool of descriptors that is empty refuses, as another driver may: this PC's gives more than the pool was made for.
//
// With BF_RULES_PAINT=1 it also makes such pictures seen: whatever a barrier from UNDEFINED leaves in a picture becomes
// magenta (floats: 1000, 0, 1000; depth 0.5), with 2 a NaN in floats and a middle grey elsewhere (depth 0). This PC's
// driver leaves zeros or the old picture there, so what reads it looks right here and shows garbage on another card.
//
// An array of descriptors counts as used whole, and so do the bytes of a buffer that a descriptor names. What it does not
// know: which part of a picture or of such bytes a command touches. What the program has seen the card end needs no barrier.
#include "module.h"
#include "rules.h"

#include <vulkan/vk_layer.h>

#include <chrono>
#include <filesystem>

namespace {

using namespace rules;

struct View {
  Image* image = nullptr;
  VkImageSubresourceRange range{};
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkImageViewType type = VK_IMAGE_VIEW_TYPE_2D;
  bool dead = false;
};
bool is_dynamic(VkDescriptorType t) {
  return t == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC || t == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
}
bool is_uniform(VkDescriptorType t) {
  return t == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER || t == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
}
bool is_buffer(VkDescriptorType t) {
  return is_uniform(t) || t == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER || t == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
}
struct SetLayout {
  struct Binding {
    uint32_t offset, count;
    VkDescriptorType type;
    VkShaderStageFlags stages;
    uint32_t dynamic;  // which of the set's dynamic offsets is its first
  };
  std::map<uint32_t, Binding> bindings;
  uint32_t total = 0, dynamic = 0;
};
struct Slot {
  View* view = nullptr;
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  Buffer* buffer = nullptr;
  VkDeviceSize offset = 0, range = 0;
};
struct Pool {
  std::map<VkDescriptorType, int64_t> made, left;
  int64_t sets = 0, sets_left = 0;
};
struct Set {
  SetLayout* layout = nullptr;
  Pool* pool = nullptr;
  std::vector<Slot> slots;
};
struct Layout {
  std::vector<const SetLayout*> sets;
  std::vector<VkPushConstantRange> push;
};
struct Targets {  // what a pipeline draws into, or what a pass has bound
  std::vector<VkFormat> color;
  VkFormat depth = VK_FORMAT_UNDEFINED, stencil = VK_FORMAT_UNDEFINED;
  uint32_t samples = 0;  // 0: no target says
};
struct Pipeline {
  std::vector<Used> used;
  uint32_t vertices = 0;  // the vertex buffers it takes, a bit each
  const Layout* layout = nullptr;
  Targets targets;
  uint32_t dynamic = 0, needs = 0;  // VkDynamicState, a bit each: those that are set while recording, and those that count
};
struct Pass {
  std::vector<VkAttachmentDescription> attachments;
  struct Sub {
    std::vector<VkAttachmentReference> color, input, resolve;
    VkAttachmentReference depth{VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_UNDEFINED};
  };
  std::vector<Sub> subs;
  std::vector<VkSubpassDependency> dependencies;

  std::vector<VkImageLayout> layouts(uint32_t sub) const {
    std::vector<VkImageLayout> out(attachments.size(), VK_IMAGE_LAYOUT_UNDEFINED);
    auto take = [&](const VkAttachmentReference& r) {
      if (r.attachment < out.size()) out[r.attachment] = r.layout;
    };
    for (const auto& r : subs[sub].color) take(r);
    for (const auto& r : subs[sub].input) take(r);
    for (const auto& r : subs[sub].resolve) take(r);
    take(subs[sub].depth);
    return out;
  }
};

struct Bound {
  Buffer* buffer = nullptr;
  VkDeviceSize offset = 0;
};
struct Commands {
  std::vector<Event> events;
  const Pipeline* pipeline[2] = {};
  Set* sets[2][8] = {};
  std::vector<uint32_t> offsets[2][8];  // the dynamic offsets of each
  Bound vertices[32], indices;
  uint32_t index_bytes = 2;
  std::unordered_set<uint64_t> seen;  // what was read since the last command that could change it
  bool in_pass = false;
  const Pass* pass = nullptr;
  const std::vector<View*>* targets = nullptr;
  uint32_t sub = 0;
  uint32_t in_place = 0;  // the draws of this subpass that read a target which it writes too
  std::vector<const View*> dropped;  // the targets that the pass does not keep
  uint32_t family = 0;  // of its queue; it outlives the commands
  Targets now;                        // the targets of the pass
  uint32_t states = 0;                // VkDynamicState, a bit each: what was set since the begin and still counts
  const Layout* set_layouts[2][8] = {};  // the pipeline layout that each set was bound with
  const Pipeline* fits[2] = {};       // looked at since the pass, the pipeline, a set or a state changed
};

#define BF_NEXT(X)                                                                                                      \
  X(DestroyDevice) X(CreateImage) X(DestroyImage) X(CreateImageView) X(DestroyImageView) X(GetSwapchainImagesKHR)       \
  X(CreateShaderModule) X(CreateGraphicsPipelines) X(CreateComputePipelines) X(CreateRenderPass) X(CreateFramebuffer)   \
  X(CreateDescriptorSetLayout) X(AllocateDescriptorSets) X(UpdateDescriptorSets) X(BeginCommandBuffer)                  \
  X(CreateBuffer) X(DestroyBuffer) X(CreatePipelineLayout) X(CreateDescriptorPool) X(ResetDescriptorPool)               \
  X(FreeDescriptorSets) X(DestroyDescriptorPool) X(CmdBindVertexBuffers) X(CmdBindIndexBuffer) X(CmdCopyBuffer)         \
  X(CmdFillBuffer) X(CmdUpdateBuffer) X(CmdCopyQueryPoolResults)                                                        \
  X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdDraw) X(CmdDrawIndexed) X(CmdDrawIndirect) X(CmdDrawIndexedIndirect) \
  X(CmdDispatch) X(CmdDispatchIndirect) X(CmdBeginRenderPass) X(CmdNextSubpass) X(CmdEndRenderPass)                     \
  X(CmdBeginRendering) X(CmdBeginRenderingKHR) X(CmdEndRendering) X(CmdEndRenderingKHR) X(CmdPipelineBarrier)           \
  X(CmdCopyImage) X(CmdCopyBufferToImage) X(CmdCopyImageToBuffer) X(CmdBlitImage) X(CmdResolveImage)                    \
  X(CmdClearColorImage) X(CmdClearDepthStencilImage) X(QueueSubmit) X(QueueSubmit2) X(QueueSubmit2KHR)                  \
  X(WaitSemaphores) X(WaitSemaphoresKHR) X(GetSemaphoreCounterValue) X(GetSemaphoreCounterValueKHR) X(WaitForFences)    \
  X(GetFenceStatus) X(QueueWaitIdle) X(DeviceWaitIdle)                                                                  \
  X(QueuePresentKHR) X(CreateSampler) X(SetDebugUtilsObjectNameEXT) X(CreateSwapchainKHR) X(CreateCommandPool)          \
  X(AllocateCommandBuffers) X(CmdSetViewport) X(CmdSetScissor) X(CmdSetLineWidth) X(CmdSetDepthBias)                    \
  X(CmdSetBlendConstants) X(CmdSetDepthBounds) X(CmdSetStencilCompareMask) X(CmdSetStencilWriteMask)                    \
  X(CmdSetStencilReference)
struct Next {
  PFN_vkGetDeviceProcAddr get = nullptr;
#define BF_POINTER(name) PFN_vk##name name = nullptr;
  BF_NEXT(BF_POINTER)
#undef BF_POINTER
};

std::mutex g_lock;
PFN_vkGetInstanceProcAddr g_instance_next = nullptr;
Next g_next;  // of the last device made: a program has one
VkPhysicalDeviceFeatures g_features{};
bool g_float16 = false;
Report& g_report = *new Report;  // never destroyed: the driver's threads may outlive it
Order& g_order = *new Order{g_report, {}};
// What was made. Nothing is ever given back: a dead picture is still known by what was recorded with it.
template <class Handle, class What>
struct Known {
  std::unordered_map<Handle, What*> map;
  What* find(Handle h) const {
    const auto it = map.find(h);
    return it == map.end() ? nullptr : it->second;
  }
  What* take(Handle h) {
    What* found = find(h);
    map.erase(h);
    return found;
  }
};
auto& g_images = *new Known<VkImage, Image>;
auto& g_views = *new Known<VkImageView, View>;
auto& g_buffers = *new Known<VkBuffer, Buffer>;
auto& g_modules = *new Known<VkShaderModule, Module>;
auto& g_pipeline_layouts = *new Known<VkPipelineLayout, Layout>;
auto& g_pipelines = *new Known<VkPipeline, Pipeline>;
auto& g_passes = *new Known<VkRenderPass, Pass>;
auto& g_framebuffers = *new Known<VkFramebuffer, std::vector<View*>>;
auto& g_layouts = *new Known<VkDescriptorSetLayout, SetLayout>;
auto& g_pools = *new Known<VkDescriptorPool, Pool>;
auto& g_sets = *new Known<VkDescriptorSet, Set>;
auto& g_commands = *new Known<VkCommandBuffer, Commands>;
auto& g_chains = *new std::unordered_map<VkSwapchainKHR, std::vector<VkImage>>;
auto& g_chain_infos = *new std::unordered_map<VkSwapchainKHR, VkSwapchainCreateInfoKHR>;
auto& g_command_pools = *new std::unordered_map<VkCommandPool, uint32_t>;
VkInstance g_instance = VK_NULL_HANDLE;
std::vector<VkQueueFamilyProperties> g_families;
const int g_paint = std::getenv("BF_RULES_PAINT") ? std::atoi(std::getenv("BF_RULES_PAINT")) : 0;

uint32_t here() { return g_report.traces.here(); }

Commands& of(VkCommandBuffer cmd) {
  Commands*& c = g_commands.map[cmd];
  if (!c) c = new Commands;
  return *c;
}

void check_usage(const Image* image, VkImageUsageFlags needs, const char* what, uint32_t trace) {
  if (!(image->info.usage & needs))
    g_report.found("usage", image, trace, 0, "%s: the picture was not made for it (usage 0x%x)", what, needs);
}

void outside(const Commands& c, const char* what) {
  if (c.in_pass) g_report.found("place", nullptr, here(), 0, "%s inside a render pass", what);
}

// A command's use of a part of a buffer.
void touch(Commands& c, const char* what, Buffer* b, VkDeviceSize begin, VkDeviceSize end, VkBufferUsageFlags needs, Stages stages,
           Access access) {
  if (!b) return;
  const bool wrong = b->dead || !(b->usage & needs) || end > b->size;
  if (!wrong && !b->cards()) return;
  if (!wrong && !(access & kWrites)) {
    uint64_t key = uint64_t(uintptr_t(b));
    for (const uint64_t x : {uint64_t(begin), uint64_t(end), uint64_t(stages) << 32 | access}) key = (key ^ x) * 0x9E3779B97F4A7C15ull, key ^= key >> 29;
    if (!c.seen.insert(key).second) return;
  }
  const uint32_t trace = here();
  if (b->dead) return g_report.found("gone", b, trace, 0, "%s: the buffer was destroyed", what);
  if (!(b->usage & needs)) g_report.found("usage", b, trace, 0, "%s: the buffer was not made for it (usage 0x%x)", what, needs);
  if (end > b->size) g_report.found("range", b, trace, 0, "%s reaches past the end of the buffer", what);
  if (!b->cards() || begin >= std::min(end, b->size)) return;
  Event e{Does::kUse};
  e.what = what, e.buffer = b, e.begin = begin, e.end = std::min(end, b->size), e.stages = stages, e.access = access, e.trace = trace;
  c.events.push_back(e);
}

void add_use(Commands& c, const char* what, Image* image, const VkImageSubresourceRange& range, VkImageLayout layout,
             Stages stages, Access access, uint32_t trace, bool target = false, bool whole = false) {
  Event e{Does::kUse};
  e.what = what, e.image = image, e.range = range, e.from = layout, e.stages = stages, e.access = access, e.trace = trace;
  e.target = target, e.whole = whole;
  c.events.push_back(e);
}
void add_change(Commands& c, const char* what, Image* image, const VkImageSubresourceRange& range, VkImageLayout from,
                VkImageLayout to, Stages src, Access src_access, Stages dst, Access dst_access, uint32_t trace) {
  Event e{Does::kChange};
  e.what = what, e.image = image, e.range = range, e.from = from, e.to = to, e.stages = src, e.access = src_access;
  e.dst = dst, e.dst_access = dst_access, e.trace = trace;
  c.events.push_back(e);
}
void add_drop(Commands& c, const View* v, uint32_t trace) {
  Event e{Does::kDrop};
  e.what = "the end of a pass", e.image = v->image, e.range = v->range, e.trace = trace;
  c.events.push_back(e);
}
void add_for_all(Commands& c, Stages src, Access src_access, Stages dst, Access dst_access, uint32_t trace) {
  Event e{Does::kAll};
  e.stages = src, e.access = src_access, e.dst = dst, e.dst_access = dst_access, e.trace = trace;
  c.events.push_back(e);
}

Number number_of(VkFormat f, VkImageAspectFlags aspect) {
  if (aspect == VK_IMAGE_ASPECT_STENCIL_BIT) return Number::kUint;
  switch (f) {
    case VK_FORMAT_R8_UINT: case VK_FORMAT_R8G8_UINT: case VK_FORMAT_R8G8B8A8_UINT: case VK_FORMAT_A8B8G8R8_UINT_PACK32:
    case VK_FORMAT_A2B10G10R10_UINT_PACK32: case VK_FORMAT_R16_UINT: case VK_FORMAT_R16G16_UINT: case VK_FORMAT_R16G16B16A16_UINT:
    case VK_FORMAT_R32_UINT: case VK_FORMAT_R32G32_UINT: case VK_FORMAT_R32G32B32_UINT: case VK_FORMAT_R32G32B32A32_UINT:
      return Number::kUint;
    case VK_FORMAT_R8_SINT: case VK_FORMAT_R8G8_SINT: case VK_FORMAT_R8G8B8A8_SINT: case VK_FORMAT_R16_SINT: case VK_FORMAT_R16G16_SINT:
    case VK_FORMAT_R16G16B16A16_SINT: case VK_FORMAT_R32_SINT: case VK_FORMAT_R32G32_SINT: case VK_FORMAT_R32G32B32A32_SINT:
      return Number::kInt;
    default: return Number::kFloat;
  }
}
// A view beside the way in which the shader reads it.
void check_view(const Used& u, const View& v, const char* what, uint32_t trace) {
  constexpr VkImageAspectFlags kBoth = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
  if ((v.range.aspectMask & kBoth) == kBoth)
    g_report.found("fit", v.image, trace, 0, "%s: a shader reads a view of the depth and the stencil at once", what);
  if (const Number has = number_of(v.format, v.range.aspectMask); u.number != Number::kNone && u.number != has)
    g_report.found("fit", v.image, trace, 0, "%s: a shader reads %s, and the view has %s", what, number_name(u.number), number_name(has));
  const bool more = v.image->info.samples > VK_SAMPLE_COUNT_1_BIT;
  if (u.view >= 0 && ((u.view & 15) != int(v.type) || (u.view >= 16) != more))
    g_report.found("fit", v.image, trace, 0, "%s: a shader reads a view of kind %d%s, and it is one of kind %d%s", what, u.view & 15,
                   u.view >= 16 ? " with samples" : "", int(v.type), more ? " with samples" : "");
}

bool same(const SetLayout* a, const SetLayout* b) {
  if (a == b) return true;
  if (!a || !b || a->bindings.size() != b->bindings.size()) return false;
  for (auto x = a->bindings.begin(), y = b->bindings.begin(); x != a->bindings.end(); ++x, ++y)
    if (x->first != y->first || x->second.count != y->second.count || x->second.type != y->second.type || x->second.stages != y->second.stages)
      return false;
  return true;
}
bool same_push(const Layout& a, const Layout& b) {
  return a.push.size() == b.push.size() && (a.push.empty() || !std::memcmp(a.push.data(), b.push.data(), a.push.size() * sizeof(a.push[0])));
}
constexpr const char* kStates[] = {"viewport", "scissor", "line width", "depth bias", "blend constants",
                                   "depth bounds", "stencil's compare mask", "stencil's write mask", "stencil reference"};

// The bound pipeline beside the sets, the targets and the states that a draw or a dispatch finds.
void check_fit(Commands& c, bool compute, const char* what) {
  const Pipeline& p = *c.pipeline[compute];
  if (c.fits[compute] == &p) return;
  c.fits[compute] = &p;
  const uint32_t trace = here();
  uint32_t last = 0;
  for (const Used& u : p.used) last = std::max(last, u.set + 1);
  for (uint32_t s = 0; p.layout && s < last && s < 8; ++s) {
    const Layout* bound = c.set_layouts[compute][s];
    if (!bound || !c.sets[compute][s]) continue;  // `look` says so
    if (std::none_of(p.used.begin(), p.used.end(), [&](const Used& u) { return u.set == s; })) continue;
    bool fits = same_push(*bound, *p.layout);
    for (uint32_t k = 0; k <= s; ++k)
      fits = fits && k < bound->sets.size() && k < p.layout->sets.size() && same(bound->sets[k], p.layout->sets[k]);
    if (!fits) g_report.found("fit", nullptr, trace, 0, "%s: set %u was bound with a layout that is not the pipeline's", what, s);
  }
  if (compute) return;
  if (const uint32_t without = p.dynamic & p.needs & ~c.states)
    for (uint32_t k = 0; k < std::size(kStates); ++k)
      if (without >> k & 1) g_report.found("fit", nullptr, trace, 0, "%s: nobody has set the %s", what, kStates[k]);
  if (!c.in_pass) return;
  const Targets &has = c.now, &wants = p.targets;
  if (has.color.size() != wants.color.size())
    g_report.found("fit", nullptr, trace, 0, "%s: a pipeline for %d color targets in a pass with %d", what, int(wants.color.size()), int(has.color.size()));
  for (size_t k = 0; k < std::min(has.color.size(), wants.color.size()); ++k)
    if (has.color[k] != wants.color[k])
      g_report.found("fit", nullptr, trace, 0, "%s: a pipeline for color target %d of format %d in a pass with format %d", what, int(k), int(wants.color[k]), int(has.color[k]));
  if (has.depth != wants.depth || has.stencil != wants.stencil)
    g_report.found("fit", nullptr, trace, 0, "%s: a pipeline for depth %d and stencil %d in a pass with %d and %d", what, int(wants.depth), int(wants.stencil), int(has.depth), int(has.stencil));
  if (has.samples && wants.samples != has.samples)
    g_report.found("fit", nullptr, trace, 0, "%s: a pipeline for %u samples in a pass with %u", what, wants.samples, has.samples);
}

View* target_of(const Commands& c, size_t k) {
  View* v = c.targets && k < c.targets->size() ? (*c.targets)[k] : nullptr;
  return v && v->image ? v : nullptr;
}
bool names(const std::vector<VkAttachmentReference>& refs, uint32_t attachment) {
  return std::any_of(refs.begin(), refs.end(), [&](const VkAttachmentReference& r) { return r.attachment == attachment; });
}
// A draw that reads a target of its own pass. The read itself stands at the begin of the pass (begin_sub), before what the
// pass writes. What an earlier draw of the pass wrote may be read only behind a barrier within the pass.
void look_in_place(Commands& c, const char* what, const Used& u, const View& view, VkImageLayout layout) {
  const uint32_t trace = here();
  if (view.dead) return g_report.found("gone", view.image, trace, 0, "%s: a descriptor's view was destroyed", what);
  check_usage(view.image, VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT, what, trace);
  check_view(u, view, what, trace);
  if (!c.pass) return g_report.found("fit", view.image, trace, 0, "%s reads a target in place outside a render pass", what);
  const Pass::Sub& sub = c.pass->subs[c.sub];
  for (const VkAttachmentReference& r : sub.input) {
    const View* const target = r.attachment == VK_ATTACHMENT_UNUSED ? nullptr : target_of(c, r.attachment);
    if (!target || target->image != view.image) continue;
    if (r.layout != layout)
      g_report.found("fit", view.image, trace, 0, "%s: a target read in place is in %s in the pass and in %s in the set", what,
                     layout_name(r.layout), layout_name(layout));
    if (names(sub.color, r.attachment) && c.in_place++)
      g_report.found("race", view.image, trace, 0, "%s reads in place what a draw before it in the same pass wrote", what);
    return;
  }
  g_report.found("fit", view.image, trace, 0, "%s reads in place what its pass does not name for that", what);
}

// The pictures and buffers that the bound pipeline's shaders look at.
void look(Commands& c, bool compute, const char* what) {
  ++g_report.draws;
  if (!c.pipeline[compute]) return;
  check_fit(c, compute, what);
  uint32_t trace = 0;
  for (const Used& u : c.pipeline[compute]->used) {
    const Set* set = u.set < 8 ? c.sets[compute][u.set] : nullptr;
    if (!set || !set->layout) {
      if (!trace) trace = here();
      g_report.found("place", nullptr, trace, 0, "%s: set %u is not bound", what, u.set);
      continue;
    }
    const auto it = set->layout->bindings.find(u.binding);
    if (it == set->layout->bindings.end()) continue;
    const SetLayout::Binding& b = it->second;
    for (uint32_t k = 0; k < b.count; ++k) {
      const Slot& slot = set->slots[b.offset + k];
      if (u.buffer()) {
        if (!slot.buffer || !is_buffer(b.type)) continue;
        const std::vector<uint32_t>& offsets = c.offsets[compute][u.set];
        const VkDeviceSize begin = slot.offset + (is_dynamic(b.type) && b.dynamic + k < offsets.size() ? offsets[b.dynamic + k] : 0);
        const VkDeviceSize end = slot.range == VK_WHOLE_SIZE ? std::max(slot.buffer->size, begin) : begin + slot.range;
        touch(c, what, slot.buffer, begin, end, is_uniform(b.type) ? VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT : VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
              u.stages, is_uniform(b.type) ? Access(VK_ACCESS_UNIFORM_READ_BIT)
                                           : (u.reads ? VK_ACCESS_SHADER_READ_BIT : 0) | (u.writes ? VK_ACCESS_SHADER_WRITE_BIT : 0));
        continue;
      }
      if (!slot.view || !slot.view->image) continue;
      if (u.in_place()) {
        look_in_place(c, what, u, *slot.view, slot.layout);
        continue;
      }
      const uint64_t key = uint64_t(uintptr_t(slot.view)) * 0x9E3779B97F4A7C15ull ^ uint64_t(slot.layout) << 40 ^ uint64_t(u.stages) << 8;
      if (!u.writes && !c.seen.insert(key).second) continue;
      if (!trace) trace = here();
      if (slot.view->dead) {
        g_report.found("gone", slot.view->image, trace, 0, "%s: a descriptor's view was destroyed", what);
        continue;
      }
      check_usage(slot.view->image, u.storage() ? VK_IMAGE_USAGE_STORAGE_BIT : VK_IMAGE_USAGE_SAMPLED_BIT, what, trace);
      check_view(u, *slot.view, what, trace);
      add_use(c, what, slot.view->image, slot.view->range, slot.layout, u.stages,
              (u.reads ? VK_ACCESS_SHADER_READ_BIT : 0) | (u.writes ? VK_ACCESS_SHADER_WRITE_BIT : 0), trace);
    }
  }
}

void draw_into(Commands& c, const char* what, const View* view, VkImageLayout layout, bool loads, uint32_t trace) {
  if (view->dead) return g_report.found("gone", view->image, trace, 0, "%s: the target's view was destroyed", what);
  const VkFormat f = view->image->info.format;
  const bool depth = f >= VK_FORMAT_D16_UNORM && f <= VK_FORMAT_D32_SFLOAT_S8_UINT;
  const bool fixed = layout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL || layout == VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL ||
                     layout == VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL || layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  check_usage(view->image, depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, what, trace);
  Access access = 0;
  if (depth) access = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | (fixed ? 0 : VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
  else access = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | (loads ? VK_ACCESS_COLOR_ATTACHMENT_READ_BIT : 0);
  add_use(c, what, view->image, view->range, layout, depth ? kDepthStages : Stages(VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT),
          access, trace, true, !loads);
}

// The vertex buffers of a draw, and the indices from `first` on, or all.
void look_vertices(Commands& c, const char* what) {
  if (!c.pipeline[0]) return;
  for (uint32_t k = 0; k < 32; ++k)
    if (c.pipeline[0]->vertices >> k & 1 && c.vertices[k].buffer)
      touch(c, what, c.vertices[k].buffer, c.vertices[k].offset, c.vertices[k].buffer->size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
            VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT);
}
void look_indices(Commands& c, const char* what, uint32_t first, uint32_t count) {
  if (!c.indices.buffer) return;
  const VkDeviceSize begin = c.indices.offset + VkDeviceSize(first) * c.index_bytes;
  touch(c, what, c.indices.buffer, begin, count == ~0u ? c.indices.buffer->size : begin + VkDeviceSize(count) * c.index_bytes,
        VK_BUFFER_USAGE_INDEX_BUFFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, VK_ACCESS_INDEX_READ_BIT);
}
void look_indirect(Commands& c, const char* what, VkBuffer buffer, VkDeviceSize begin, VkDeviceSize bytes) {
  touch(c, what, g_buffers.find(buffer), begin, begin + bytes, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
        VK_ACCESS_INDIRECT_COMMAND_READ_BIT);
}

// ---------------------------------------------------------------------------------------------------------------------
// What is made.

#define BF_CALL VKAPI_ATTR
#define BF_LOCK std::lock_guard<std::mutex> lock(g_lock)

// The kinds of pictures that are painted: no compressed ones (a copy fills them) and none that lives in a tile's memory.
bool is_float(VkFormat f) {
  return f == VK_FORMAT_R16_SFLOAT || f == VK_FORMAT_R16G16_SFLOAT || f == VK_FORMAT_R16G16B16A16_SFLOAT || f == VK_FORMAT_R32_SFLOAT ||
         f == VK_FORMAT_R32G32_SFLOAT || f == VK_FORMAT_R32G32B32A32_SFLOAT || f == VK_FORMAT_B10G11R11_UFLOAT_PACK32;
}
bool is_whole(VkFormat f) {  // whole numbers
  return f == VK_FORMAT_R8_UINT || f == VK_FORMAT_R8G8_UINT || f == VK_FORMAT_R8G8B8A8_UINT || f == VK_FORMAT_R16_UINT ||
         f == VK_FORMAT_R16G16_UINT || f == VK_FORMAT_R16G16B16A16_UINT || f == VK_FORMAT_R32_UINT || f == VK_FORMAT_R32G32_UINT ||
         f == VK_FORMAT_R32G32B32A32_UINT || f == VK_FORMAT_R8_SINT || f == VK_FORMAT_R16_SINT || f == VK_FORMAT_R32_SINT;
}
bool is_depth(VkFormat f) { return f >= VK_FORMAT_D16_UNORM && f <= VK_FORMAT_D32_SFLOAT_S8_UINT && f != VK_FORMAT_S8_UINT; }
bool painted(const VkImageCreateInfo& i) {
  return g_paint && i.format != VK_FORMAT_UNDEFINED && i.format < VK_FORMAT_BC1_RGB_UNORM_BLOCK && i.tiling == VK_IMAGE_TILING_OPTIMAL &&
         !(i.usage & VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT) && !(i.flags & VK_IMAGE_CREATE_SPARSE_BINDING_BIT);
}
void paint(VkCommandBuffer cmd, const VkImageMemoryBarrier& b, VkFormat format) {
  if (is_depth(format)) {
    const VkClearDepthStencilValue value{g_paint == 2 ? 0.0f : 0.5f, 0xAA};
    return g_next.CmdClearDepthStencilImage(cmd, b.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &value, 1, &b.subresourceRange);
  }
  VkClearColorValue value{};
  for (int k = 0; k < 4; ++k) {
    if (is_whole(format)) value.uint32[k] = 0x7F;
    else if (is_float(format) && g_paint == 2) value.uint32[k] = 0x7FC00000;
    else if (g_paint == 2) value.float32[k] = 0.5f;
    else value.float32[k] = (k == 1 ? 0.0f : 1.0f) * (is_float(format) && k < 3 ? 1000.0f : 1.0f);
  }
  g_next.CmdClearColorImage(cmd, b.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &value, 1, &b.subresourceRange);
}

BF_CALL VkResult VKAPI_CALL CreateImage(VkDevice d, const VkImageCreateInfo* info, const VkAllocationCallbacks* a, VkImage* out) {
  VkImageCreateInfo wider = *info;
  if (painted(*info)) wider.usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  const VkResult r = g_next.CreateImage(d, &wider, a, out);
  if (r != VK_SUCCESS) return r;
  BF_LOCK;
  auto* i = new Image;
  i->trace = here(), i->info = *info;
  i->parts.resize(size_t(i->mips()) * i->layers());
  for (Part& p : i->parts) p.layout = info->initialLayout, p.barriers = g_order.barriers.size();
  g_images.map[*out] = i;
  ++g_report.pictures;
  char text[100];
  std::snprintf(text, sizeof(text), "picture format %d usage 0x%x samples %d", int(info->format), info->usage, int(info->samples));
  ++g_report.inventory[text];
  return r;
}
BF_CALL void VKAPI_CALL DestroyImage(VkDevice d, VkImage image, const VkAllocationCallbacks* a) {
  {
    BF_LOCK;
    if (Image* i = g_images.take(image)) i->dead = true;
  }
  g_next.DestroyImage(d, image, a);
}
BF_CALL VkResult VKAPI_CALL CreateBuffer(VkDevice d, const VkBufferCreateInfo* info, const VkAllocationCallbacks* a, VkBuffer* out) {
  const VkResult r = g_next.CreateBuffer(d, info, a, out);
  if (r != VK_SUCCESS) return r;
  BF_LOCK;
  auto* b = new Buffer;
  b->trace = here(), b->size = info->size, b->usage = info->usage;
  g_buffers.map[*out] = b;
  char text[60];
  std::snprintf(text, sizeof(text), "buffer usage 0x%x", info->usage);
  ++g_report.inventory[text];
  return r;
}
BF_CALL void VKAPI_CALL DestroyBuffer(VkDevice d, VkBuffer buffer, const VkAllocationCallbacks* a) {
  {
    BF_LOCK;
    if (Buffer* b = g_buffers.take(buffer)) b->dead = true, b->written.clear(), b->readers.clear();
  }
  g_next.DestroyBuffer(d, buffer, a);
}
BF_CALL VkResult VKAPI_CALL CreateImageView(VkDevice d, const VkImageViewCreateInfo* info, const VkAllocationCallbacks* a,
                                            VkImageView* out) {
  const VkResult r = g_next.CreateImageView(d, info, a, out);
  if (r != VK_SUCCESS) return r;
  BF_LOCK;
  Image* i = g_images.find(info->image);
  g_views.map[*out] = new View{i, info->subresourceRange, info->format, info->viewType};
  if (!i || i->shown) return r;
  if (info->format != i->info.format && !(i->info.flags & VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT))
    g_report.found("fit", i, here(), i->trace, "a view of format %d of a picture whose views may not have another one", int(info->format));
  const bool cube = info->viewType == VK_IMAGE_VIEW_TYPE_CUBE || info->viewType == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
  const bool flat = i->info.imageType == VK_IMAGE_TYPE_3D && info->viewType != VK_IMAGE_VIEW_TYPE_3D;
  if ((cube && !(i->info.flags & VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT)) || (flat && !(i->info.flags & VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT)))
    g_report.found("fit", i, here(), i->trace, "a view of kind %d of a picture that was not made for it", int(info->viewType));
  return r;
}
BF_CALL void VKAPI_CALL DestroyImageView(VkDevice d, VkImageView view, const VkAllocationCallbacks* a) {
  {
    BF_LOCK;
    if (View* v = g_views.take(view)) v->dead = true;
  }
  g_next.DestroyImageView(d, view, a);
}
BF_CALL VkResult VKAPI_CALL CreateSwapchainKHR(VkDevice d, const VkSwapchainCreateInfoKHR* info, const VkAllocationCallbacks* a,
                                               VkSwapchainKHR* out) {
  VkSwapchainCreateInfoKHR wider = *info;
  if (g_paint) wider.imageUsage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  const VkResult r = g_next.CreateSwapchainKHR(d, &wider, a, out);
  if (r != VK_SUCCESS) return r;
  BF_LOCK;
  g_chain_infos[*out] = *info;
  return r;
}
BF_CALL VkResult VKAPI_CALL CreateCommandPool(VkDevice d, const VkCommandPoolCreateInfo* info, const VkAllocationCallbacks* a,
                                              VkCommandPool* out) {
  const VkResult r = g_next.CreateCommandPool(d, info, a, out);
  if (r != VK_SUCCESS) return r;
  BF_LOCK;
  g_command_pools[*out] = info->queueFamilyIndex;
  return r;
}
BF_CALL VkResult VKAPI_CALL AllocateCommandBuffers(VkDevice d, const VkCommandBufferAllocateInfo* info, VkCommandBuffer* out) {
  const VkResult r = g_next.AllocateCommandBuffers(d, info, out);
  if (r != VK_SUCCESS) return r;
  BF_LOCK;
  for (uint32_t k = 0; k < info->commandBufferCount; ++k) of(out[k]).family = g_command_pools[info->commandPool];
  return r;
}
BF_CALL VkResult VKAPI_CALL GetSwapchainImagesKHR(VkDevice d, VkSwapchainKHR chain, uint32_t* count, VkImage* images) {
  const VkResult r = g_next.GetSwapchainImagesKHR(d, chain, count, images);
  if (!images) return r;
  BF_LOCK;
  for (uint32_t k = 0; k < *count; ++k) {
    auto* i = new Image;
    i->trace = here(), i->shown = true, i->info.usage = ~0u, i->info.samples = VK_SAMPLE_COUNT_1_BIT;
    const VkSwapchainCreateInfoKHR& made = g_chain_infos[chain];
    i->info.format = made.imageFormat, i->info.extent = {made.imageExtent.width, made.imageExtent.height, 1};
    i->parts.resize(1);
    i->parts[0].barriers = g_order.barriers.size();
    g_images.map[images[k]] = i;
  }
  g_chains[chain].assign(images, images + *count);
  return r;
}
BF_CALL VkResult VKAPI_CALL CreateShaderModule(VkDevice d, const VkShaderModuleCreateInfo* info, const VkAllocationCallbacks* a,
                                               VkShaderModule* out) {
  const VkResult r = g_next.CreateShaderModule(d, info, a, out);
  if (r != VK_SUCCESS) return r;
  BF_LOCK;
  g_modules.map[*out] = read_module(info->pCode, info->codeSize / 4, g_features, g_float16, [](bool has, const char* what) {
    if (!has) g_report.found("feature", nullptr, here(), 0, "a shader needs %s, and the device was not asked for it", what);
  });
  // BF_RULES_SHADERS=<folder>: each shader as a file, for spirv-val (run.py shaders --folder).
  if (const char* folder = std::getenv("BF_RULES_SHADERS")) {
    uint64_t hash = 0xCBF29CE484222325ull;
    for (size_t k = 0; k < info->codeSize / 4; ++k) hash = (hash ^ info->pCode[k]) * 0x100000001B3ull;
    char name[32];
    std::snprintf(name, sizeof(name), "/%016llx.spv", static_cast<unsigned long long>(hash));
    const std::string path = std::string(folder) + name;
    if (!std::filesystem::exists(path))
      if (std::FILE* f = std::fopen(path.c_str(), "wb")) std::fwrite(info->pCode, 1, info->codeSize, f), std::fclose(f);
  }
  return r;
}
bool takes(Kind kind, VkDescriptorType t) {
  switch (kind) {
    case Kind::kUniform: return is_uniform(t);
    case Kind::kStorage: return is_buffer(t) && !is_uniform(t);
    case Kind::kPicture: return t == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE || t == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    case Kind::kStoragePicture: return t == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    case Kind::kInPlace: return t == VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT;
    case Kind::kSampler: return t == VK_DESCRIPTOR_TYPE_SAMPLER || t == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    default: return t == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  }
}
Pipeline* pipeline_of(const VkPipelineShaderStageCreateInfo* stages, uint32_t count, VkPipelineLayout layout) {
  auto* out = new Pipeline;
  const Layout* l = out->layout = g_pipeline_layouts.find(layout);
  for (uint32_t k = 0; k < count; ++k) {
    const Module* m = g_modules.find(stages[k].module);
    if (!m) continue;
    out->used.insert(out->used.end(), m->used.begin(), m->used.end());
    if (!l) continue;
    for (const Used& u : m->used) {
      const SetLayout* s = u.set < l->sets.size() ? l->sets[u.set] : nullptr;
      const auto it = s ? s->bindings.find(u.binding) : std::map<uint32_t, SetLayout::Binding>::const_iterator();
      if (!s || it == s->bindings.end())
        g_report.found("fit", nullptr, here(), 0, "a shader (stage 0x%x) uses set %u binding %u, which the pipeline's layout has not", stages[k].stage, u.set, u.binding);
      else if (!takes(u.kind, it->second.type))
        g_report.found("fit", nullptr, here(), 0, "set %u binding %u is %s in a shader and a descriptor of type %d in the layout", u.set, u.binding, kind_name(u.kind), int(it->second.type));
      else if (!(it->second.stages & stages[k].stage))
        g_report.found("fit", nullptr, here(), 0, "set %u binding %u is used by stage 0x%x, and the layout gives it to 0x%x alone", u.set, u.binding, stages[k].stage, it->second.stages);
    }
    if (m->push && std::none_of(l->push.begin(), l->push.end(), [&](const VkPushConstantRange& r) { return r.stageFlags & stages[k].stage; }))
      g_report.found("fit", nullptr, here(), 0, "stage 0x%x reads push constants, and the layout gives it none", stages[k].stage);
  }
  return out;
}
// What a stage reads beside what the one before it gives.
void check_passed(const char* reader, const char* giver, const std::map<uint32_t, Passed>& in, const std::map<uint32_t, Passed>& out) {
  for (const auto& [place, wants] : in) {
    const auto it = out.find(place);
    if (it == out.end()) g_report.found("fit", nullptr, here(), 0, "%s reads location %u, and %s does not give it", reader, place, giver);
    else if (it->second.number != wants.number)
      g_report.found("fit", nullptr, here(), 0, "%s reads %s at location %u, and %s gives %s", reader, number_name(wants.number), place, giver, number_name(it->second.number));
    else if (it->second.components < wants.components)
      g_report.found("fit", nullptr, here(), 0, "%s reads %u components at location %u, and %s gives %u", reader, wants.components, place, giver, it->second.components);
  }
}
Targets targets_of(const Pass& pass, uint32_t sub) {
  Targets t;
  auto format = [&](const VkAttachmentReference& r) {
    if (r.attachment >= pass.attachments.size()) return VK_FORMAT_UNDEFINED;
    t.samples = pass.attachments[r.attachment].samples;
    return pass.attachments[r.attachment].format;
  };
  for (const VkAttachmentReference& r : pass.subs[sub].color) t.color.push_back(format(r));
  t.depth = t.stencil = format(pass.subs[sub].depth);
  return t;
}
// The parts of a graphics pipeline that must fit together, and what it will need while recording.
void check_graphics(const VkGraphicsPipelineCreateInfo& info, Pipeline& p) {
  const Module *before = nullptr, *pixel = nullptr;
  for (const VkShaderStageFlagBits stage : {VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_GEOMETRY_BIT, VK_SHADER_STAGE_FRAGMENT_BIT})
    for (uint32_t k = 0; k < info.stageCount; ++k) {
      if (info.pStages[k].stage != stage) continue;
      const Module* m = g_modules.find(info.pStages[k].module);
      if (!m) return;
      if (stage == VK_SHADER_STAGE_VERTEX_BIT) {
        std::map<uint32_t, Passed> given;
        if (const auto* v = info.pVertexInputState)
          for (uint32_t n = 0; n < v->vertexAttributeDescriptionCount; ++n)
            given[v->pVertexAttributeDescriptions[n].location] = {number_of(v->pVertexAttributeDescriptions[n].format, 0), 4};  // what lacks is filled up
        check_passed("a vertex shader", "no vertex buffer", m->in, given);
      } else if (before) {
        check_passed(stage == VK_SHADER_STAGE_GEOMETRY_BIT ? "a geometry shader" : "a pixel shader", "the stage before it", m->in, before->out);
      }
      if (stage == VK_SHADER_STAGE_FRAGMENT_BIT) pixel = m;
      else before = m;
    }
  if (const Pass* pass = g_passes.find(info.renderPass); pass && info.subpass < pass->subs.size()) p.targets = targets_of(*pass, info.subpass);
  for (auto* s = static_cast<const VkBaseInStructure*>(info.pNext); s; s = s->pNext) {
    if (s->sType != VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO) continue;
    const auto* r = reinterpret_cast<const VkPipelineRenderingCreateInfo*>(s);
    if (r->pColorAttachmentFormats) p.targets.color.assign(r->pColorAttachmentFormats, r->pColorAttachmentFormats + r->colorAttachmentCount);
    p.targets.depth = r->depthAttachmentFormat, p.targets.stencil = r->stencilAttachmentFormat;
  }
  if (info.pMultisampleState) p.targets.samples = info.pMultisampleState->rasterizationSamples;
  if (const auto* d = info.pDynamicState)
    for (uint32_t k = 0; k < d->dynamicStateCount; ++k)
      if (d->pDynamicStates[k] < 32) p.dynamic |= 1u << d->pDynamicStates[k];
  const auto* raster = info.pRasterizationState;
  if (!raster || raster->rasterizerDiscardEnable) return;
  p.needs = 1u << VK_DYNAMIC_STATE_VIEWPORT | 1u << VK_DYNAMIC_STATE_SCISSOR;
  if (raster->depthBiasEnable) p.needs |= 1u << VK_DYNAMIC_STATE_DEPTH_BIAS;
  if (raster->polygonMode == VK_POLYGON_MODE_LINE || (info.pInputAssemblyState && info.pInputAssemblyState->topology >= VK_PRIMITIVE_TOPOLOGY_LINE_LIST &&
                                                      info.pInputAssemblyState->topology <= VK_PRIMITIVE_TOPOLOGY_LINE_STRIP))
    p.needs |= 1u << VK_DYNAMIC_STATE_LINE_WIDTH;
  if (const auto* s = info.pDepthStencilState) {
    if (s->stencilTestEnable) p.needs |= 1u << VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK | 1u << VK_DYNAMIC_STATE_STENCIL_WRITE_MASK | 1u << VK_DYNAMIC_STATE_STENCIL_REFERENCE;
    if (s->depthBoundsTestEnable) p.needs |= 1u << VK_DYNAMIC_STATE_DEPTH_BOUNDS;
  }
  const auto* blend = info.pColorBlendState;
  for (uint32_t n = 0; blend && n < blend->attachmentCount && blend->pAttachments; ++n) {
    const VkPipelineColorBlendAttachmentState& b = blend->pAttachments[n];
    for (const VkBlendFactor x : {b.srcColorBlendFactor, b.dstColorBlendFactor, b.srcAlphaBlendFactor, b.dstAlphaBlendFactor})
      if (b.blendEnable && x >= VK_BLEND_FACTOR_CONSTANT_COLOR && x <= VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA) p.needs |= 1u << VK_DYNAMIC_STATE_BLEND_CONSTANTS;
    const VkFormat format = n < p.targets.color.size() ? p.targets.color[n] : VK_FORMAT_UNDEFINED;
    if (!b.colorWriteMask || format == VK_FORMAT_UNDEFINED) continue;
    const auto out = pixel ? pixel->out.find(n) : std::map<uint32_t, Passed>::const_iterator();
    if (!pixel || out == pixel->out.end())
      g_report.found("fit", nullptr, here(), 0, "color target %u (format %d) is written, and no shader gives it a color", n, int(format));
    else if (out->second.number != number_of(format, 0))
      g_report.found("fit", nullptr, here(), 0, "color target %u (format %d) gets %s from the shader", n, int(format), number_name(out->second.number));
  }
}
BF_CALL VkResult VKAPI_CALL CreateGraphicsPipelines(VkDevice d, VkPipelineCache cache, uint32_t count,
                                                    const VkGraphicsPipelineCreateInfo* info, const VkAllocationCallbacks* a,
                                                    VkPipeline* out) {
  const VkResult r = g_next.CreateGraphicsPipelines(d, cache, count, info, a, out);
  if (r < 0) return r;
  BF_LOCK;
  const VkPhysicalDeviceFeatures& f = g_features;
  auto need = [&](bool uses, bool has, const char* what) {
    if (uses && !has) g_report.found("feature", nullptr, here(), 0, "a pipeline needs %s, and the device was not asked for it", what);
  };
  for (uint32_t k = 0; k < count; ++k) {
    if (out[k]) {
      Pipeline* p = g_pipelines.map[out[k]] = pipeline_of(info[k].pStages, info[k].stageCount, info[k].layout);
      check_graphics(info[k], *p);
      if (const auto* s = info[k].pVertexInputState)
        for (uint32_t n = 0; n < s->vertexBindingDescriptionCount; ++n) p->vertices |= 1u << (s->pVertexBindingDescriptions[n].binding & 31);
    }
    if (const auto* s = info[k].pRasterizationState) {
      need(s->depthClampEnable, f.depthClamp, "depthClamp");
      need(s->polygonMode != VK_POLYGON_MODE_FILL, f.fillModeNonSolid, "fillModeNonSolid");
      need(s->depthBiasEnable && s->depthBiasClamp != 0.0f, f.depthBiasClamp, "depthBiasClamp");
      need(s->lineWidth != 1.0f, f.wideLines, "wideLines");
    }
    if (const auto* s = info[k].pMultisampleState) need(s->sampleShadingEnable, f.sampleRateShading, "sampleRateShading");
    if (const auto* s = info[k].pDepthStencilState) need(s->depthBoundsTestEnable, f.depthBounds, "depthBounds");
    const auto* blend = info[k].pColorBlendState;
    if (!blend) continue;
    need(blend->logicOpEnable, f.logicOp, "logicOp");
    for (uint32_t n = 0; n < blend->attachmentCount && blend->pAttachments; ++n) {
      const VkPipelineColorBlendAttachmentState& b = blend->pAttachments[n];
      bool dual = false;
      for (const VkBlendFactor x : {b.srcColorBlendFactor, b.dstColorBlendFactor, b.srcAlphaBlendFactor, b.dstAlphaBlendFactor})
        dual = dual || (x >= VK_BLEND_FACTOR_SRC1_COLOR && x <= VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA);
      need(b.blendEnable && dual, f.dualSrcBlend, "dualSrcBlend");
      need(n && std::memcmp(&b, &blend->pAttachments[0], sizeof(b)) != 0, f.independentBlend, "independentBlend");
    }
  }
  return r;
}
BF_CALL VkResult VKAPI_CALL CreateComputePipelines(VkDevice d, VkPipelineCache cache, uint32_t count,
                                                   const VkComputePipelineCreateInfo* info, const VkAllocationCallbacks* a,
                                                   VkPipeline* out) {
  const VkResult r = g_next.CreateComputePipelines(d, cache, count, info, a, out);
  if (r < 0) return r;
  BF_LOCK;
  for (uint32_t k = 0; k < count; ++k)
    if (out[k]) g_pipelines.map[out[k]] = pipeline_of(&info[k].stage, 1, info[k].layout);
  return r;
}
BF_CALL VkResult VKAPI_CALL CreateSampler(VkDevice d, const VkSamplerCreateInfo* info, const VkAllocationCallbacks* a, VkSampler* out) {
  const VkResult r = g_next.CreateSampler(d, info, a, out);
  BF_LOCK;
  if (info->anisotropyEnable && !g_features.samplerAnisotropy)
    g_report.found("feature", nullptr, here(), 0, "a sampler needs samplerAnisotropy, and the device was not asked for it");
  return r;
}
BF_CALL VkResult VKAPI_CALL CreateRenderPass(VkDevice d, const VkRenderPassCreateInfo* info, const VkAllocationCallbacks* a,
                                             VkRenderPass* out) {
  const VkResult r = g_next.CreateRenderPass(d, info, a, out);
  if (r != VK_SUCCESS) return r;
  BF_LOCK;
  auto* p = new Pass;
  p->attachments.assign(info->pAttachments, info->pAttachments + info->attachmentCount);
  p->dependencies.assign(info->pDependencies, info->pDependencies + info->dependencyCount);
  for (uint32_t k = 0; k < info->subpassCount; ++k) {
    const VkSubpassDescription& s = info->pSubpasses[k];
    Pass::Sub sub;
    sub.color.assign(s.pColorAttachments, s.pColorAttachments + s.colorAttachmentCount);
    sub.input.assign(s.pInputAttachments, s.pInputAttachments + s.inputAttachmentCount);
    if (s.pResolveAttachments) sub.resolve.assign(s.pResolveAttachments, s.pResolveAttachments + s.colorAttachmentCount);
    if (s.pDepthStencilAttachment) sub.depth = *s.pDepthStencilAttachment;
    p->subs.push_back(std::move(sub));
  }
  g_passes.map[*out] = p;
  return r;
}
BF_CALL VkResult VKAPI_CALL CreateFramebuffer(VkDevice d, const VkFramebufferCreateInfo* info, const VkAllocationCallbacks* a,
                                              VkFramebuffer* out) {
  const VkResult r = g_next.CreateFramebuffer(d, info, a, out);
  if (r != VK_SUCCESS) return r;
  BF_LOCK;
  auto* f = new std::vector<View*>;
  for (uint32_t k = 0; k < info->attachmentCount && info->pAttachments; ++k) f->push_back(g_views.find(info->pAttachments[k]));
  g_framebuffers.map[*out] = f;
  return r;
}
BF_CALL VkResult VKAPI_CALL CreateDescriptorSetLayout(VkDevice d, const VkDescriptorSetLayoutCreateInfo* info,
                                                      const VkAllocationCallbacks* a, VkDescriptorSetLayout* out) {
  const VkResult r = g_next.CreateDescriptorSetLayout(d, info, a, out);
  if (r != VK_SUCCESS) return r;
  BF_LOCK;
  auto* l = new SetLayout;
  for (uint32_t k = 0; k < info->bindingCount; ++k) {
    const VkDescriptorSetLayoutBinding& b = info->pBindings[k];
    l->bindings[b.binding] = {0, b.descriptorCount, b.descriptorType, b.stageFlags, 0};
  }
  for (auto& [binding, b] : l->bindings) {
    b.offset = l->total, l->total += b.count;
    if (is_dynamic(b.type)) b.dynamic = l->dynamic, l->dynamic += b.count;
  }
  g_layouts.map[*out] = l;
  return r;
}
// What other makers' cards for the PC allow, where this PC's allows more.
BF_CALL VkResult VKAPI_CALL CreatePipelineLayout(VkDevice d, const VkPipelineLayoutCreateInfo* info, const VkAllocationCallbacks* a,
                                                 VkPipelineLayout* out) {
  const VkResult r = g_next.CreatePipelineLayout(d, info, a, out);
  if (r != VK_SUCCESS) return r;
  BF_LOCK;
  auto* whole = g_pipeline_layouts.map[*out] = new Layout;
  for (uint32_t k = 0; k < info->setLayoutCount; ++k) whole->sets.push_back(g_layouts.find(info->pSetLayouts[k]));
  whole->push.assign(info->pPushConstantRanges, info->pPushConstantRanges + info->pushConstantRangeCount);
  auto over = [&](const char* what, uint32_t has, uint32_t most) {
    if (has > most) g_report.found("limit", nullptr, here(), 0, "a pipeline layout with %u %s: some cards allow %u", has, what, most);
  };
  uint32_t push = 0, uniform = 0, storage = 0;
  for (uint32_t k = 0; k < info->pushConstantRangeCount; ++k)
    push = std::max(push, info->pPushConstantRanges[k].offset + info->pPushConstantRanges[k].size);
  over("bytes of push constants", push, 128);
  over("sets", info->setLayoutCount, 8);
  for (const VkShaderStageFlags stage : {VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_FRAGMENT_BIT, VK_SHADER_STAGE_COMPUTE_BIT}) {
    uint32_t samplers = 0, pictures = 0, written = 0, uniforms = 0, buffers = 0;
    uniform = storage = 0;
    for (uint32_t k = 0; k < info->setLayoutCount; ++k) {
      const SetLayout* l = g_layouts.find(info->pSetLayouts[k]);
      if (!l) continue;
      for (const auto& [binding, b] : l->bindings) {
        if (b.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC) uniform += b.count;
        if (b.type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC) storage += b.count;
        if (!(b.stages & stage)) continue;
        if (b.type == VK_DESCRIPTOR_TYPE_SAMPLER || b.type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) samplers += b.count;
        if (b.type == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE || b.type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) pictures += b.count;
        if (b.type == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE) written += b.count;
        if (is_uniform(b.type)) uniforms += b.count;
        else if (is_buffer(b.type)) buffers += b.count;
      }
    }
    over("samplers in one stage", samplers, 64);
    over("pictures in one stage", pictures, 200);
    over("storage pictures in one stage", written, 64);
    over("uniform buffers in one stage", uniforms, 64);
    over("storage buffers in one stage", buffers, 64);
  }
  over("dynamic uniform buffers", uniform, 8);
  over("dynamic storage buffers", storage, 8);
  return r;
}
BF_CALL VkResult VKAPI_CALL CreateDescriptorPool(VkDevice d, const VkDescriptorPoolCreateInfo* info, const VkAllocationCallbacks* a,
                                                 VkDescriptorPool* out) {
  const VkResult r = g_next.CreateDescriptorPool(d, info, a, out);
  if (r != VK_SUCCESS) return r;
  BF_LOCK;
  auto* p = new Pool;
  p->sets = p->sets_left = info->maxSets;
  for (uint32_t k = 0; k < info->poolSizeCount; ++k) p->made[info->pPoolSizes[k].type] += info->pPoolSizes[k].descriptorCount;
  p->left = p->made;
  g_pools.map[*out] = p;
  return r;
}
BF_CALL VkResult VKAPI_CALL ResetDescriptorPool(VkDevice d, VkDescriptorPool pool, VkDescriptorPoolResetFlags flags) {
  {
    BF_LOCK;
    if (Pool* p = g_pools.find(pool)) p->left = p->made, p->sets_left = p->sets;
  }
  return g_next.ResetDescriptorPool(d, pool, flags);
}
BF_CALL void VKAPI_CALL DestroyDescriptorPool(VkDevice d, VkDescriptorPool pool, const VkAllocationCallbacks* a) {
  {
    BF_LOCK;
    g_pools.take(pool);
  }
  g_next.DestroyDescriptorPool(d, pool, a);
}
BF_CALL VkResult VKAPI_CALL FreeDescriptorSets(VkDevice d, VkDescriptorPool pool, uint32_t count, const VkDescriptorSet* sets) {
  {
    BF_LOCK;
    Pool* p = g_pools.find(pool);
    for (uint32_t k = 0; p && k < count; ++k) {
      const Set* s = g_sets.find(sets[k]);
      if (!s || !s->layout || s->pool != p) continue;
      ++p->sets_left;
      for (const auto& [binding, b] : s->layout->bindings) p->left[b.type] += b.count;
    }
  }
  return g_next.FreeDescriptorSets(d, pool, count, sets);
}
BF_CALL VkResult VKAPI_CALL AllocateDescriptorSets(VkDevice d, const VkDescriptorSetAllocateInfo* info, VkDescriptorSet* out) {
  {
    // This PC's driver gives more than a pool was made for. Another may refuse, so this one does: the program must go on.
    BF_LOCK;
    if (const Pool* p = g_pools.find(info->descriptorPool)) {
      auto left = p->left;
      bool enough = p->sets_left >= int64_t(info->descriptorSetCount);
      for (uint32_t k = 0; k < info->descriptorSetCount; ++k)
        if (const auto* l = g_layouts.find(info->pSetLayouts[k]))
          for (const auto& [binding, b] : l->bindings) enough = (left[b.type] -= b.count) >= 0 && enough;
      if (!enough) {
        ++g_report.inventory["pools that were empty and refused"];
        std::fill_n(out, info->descriptorSetCount, VkDescriptorSet(VK_NULL_HANDLE));
        return VK_ERROR_OUT_OF_POOL_MEMORY;
      }
    }
  }
  const VkResult r = g_next.AllocateDescriptorSets(d, info, out);
  if (r != VK_SUCCESS) return r;
  BF_LOCK;
  Pool* p = g_pools.find(info->descriptorPool);
  for (uint32_t k = 0; k < info->descriptorSetCount; ++k) {
    Set*& s = g_sets.map[out[k]];
    if (!s) s = new Set;
    s->layout = g_layouts.find(info->pSetLayouts[k]), s->pool = p;
    s->slots.assign(s->layout ? s->layout->total : 0, Slot{});
    if (!p || !s->layout) continue;
    --p->sets_left;
    for (const auto& [binding, b] : s->layout->bindings) p->left[b.type] -= b.count;
  }
  return r;
}
BF_CALL void VKAPI_CALL UpdateDescriptorSets(VkDevice d, uint32_t writes, const VkWriteDescriptorSet* w, uint32_t copies,
                                             const VkCopyDescriptorSet* c) {
  g_next.UpdateDescriptorSets(d, writes, w, copies, c);
  BF_LOCK;
  auto slot = [](VkDescriptorSet handle, uint32_t binding, uint32_t element) -> Slot* {
    Set* s = g_sets.find(handle);
    if (!s || !s->layout) return nullptr;
    const auto b = s->layout->bindings.find(binding);
    if (b == s->layout->bindings.end()) return nullptr;
    const size_t at = size_t(b->second.offset) + element;  // on into the next bindings, as Vulkan does
    return at < s->slots.size() ? &s->slots[at] : nullptr;
  };
  for (uint32_t k = 0; k < writes; ++k) {
    const VkDescriptorType t = w[k].descriptorType;
    if (is_buffer(t))
      for (uint32_t n = 0; n < w[k].descriptorCount; ++n)
        if (Slot* s = slot(w[k].dstSet, w[k].dstBinding, w[k].dstArrayElement + n))
          s->buffer = g_buffers.find(w[k].pBufferInfo[n].buffer), s->offset = w[k].pBufferInfo[n].offset, s->range = w[k].pBufferInfo[n].range;
    if (t != VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER && t != VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE &&
        t != VK_DESCRIPTOR_TYPE_STORAGE_IMAGE && t != VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT)
      continue;
    for (uint32_t n = 0; n < w[k].descriptorCount; ++n)
      if (Slot* s = slot(w[k].dstSet, w[k].dstBinding, w[k].dstArrayElement + n))
        s->view = g_views.find(w[k].pImageInfo[n].imageView), s->layout = w[k].pImageInfo[n].imageLayout;
  }
  for (uint32_t k = 0; k < copies; ++k)
    for (uint32_t n = 0; n < c[k].descriptorCount; ++n) {
      const Slot* from = slot(c[k].srcSet, c[k].srcBinding, c[k].srcArrayElement + n);
      if (Slot* to = slot(c[k].dstSet, c[k].dstBinding, c[k].dstArrayElement + n); to && from) *to = *from;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// What is recorded.

BF_CALL VkResult VKAPI_CALL BeginCommandBuffer(VkCommandBuffer cmd, const VkCommandBufferBeginInfo* info) {
  {
    BF_LOCK;
    Commands& c = of(cmd);
    const uint32_t family = c.family;
    c = Commands{};
    c.family = family;
  }
  return g_next.BeginCommandBuffer(cmd, info);
}
BF_CALL void VKAPI_CALL CmdBindPipeline(VkCommandBuffer cmd, VkPipelineBindPoint point, VkPipeline pipeline) {
  {
    BF_LOCK;
    Commands& c = of(cmd);
    if (point <= VK_PIPELINE_BIND_POINT_COMPUTE) c.pipeline[point] = g_pipelines.find(pipeline), c.fits[point] = nullptr;
    // A state that the pipeline brings itself is not known any more to one that wants it set.
    if (point == VK_PIPELINE_BIND_POINT_GRAPHICS && c.pipeline[0]) c.states &= c.pipeline[0]->dynamic;
  }
  g_next.CmdBindPipeline(cmd, point, pipeline);
}
BF_CALL void VKAPI_CALL CmdBindDescriptorSets(VkCommandBuffer cmd, VkPipelineBindPoint point, VkPipelineLayout layout,
                                              uint32_t first, uint32_t count, const VkDescriptorSet* sets, uint32_t offsets,
                                              const uint32_t* offset) {
  {
    BF_LOCK;
    Commands& c = of(cmd);
    if (point <= VK_PIPELINE_BIND_POINT_COMPUTE) c.fits[point] = nullptr;
    const Layout* with = g_pipeline_layouts.find(layout);
    for (uint32_t k = first; k < std::min(first + count, 8u) && point <= VK_PIPELINE_BIND_POINT_COMPUTE; ++k) c.set_layouts[point][k] = with;
    const uint32_t *next = offset, *const last = offset + offsets;
    for (uint32_t k = 0; k < count && first + k < 8 && point <= VK_PIPELINE_BIND_POINT_COMPUTE; ++k) {
      Set* s = c.sets[point][first + k] = g_sets.find(sets[k]);
      std::vector<uint32_t>& to = c.offsets[point][first + k];
      to.clear();
      for (uint32_t n = 0; s && s->layout && n < s->layout->dynamic && next != last; ++n) to.push_back(*next++);
    }
  }
  g_next.CmdBindDescriptorSets(cmd, point, layout, first, count, sets, offsets, offset);
}
BF_CALL void VKAPI_CALL CmdBindVertexBuffers(VkCommandBuffer cmd, uint32_t first, uint32_t count, const VkBuffer* buffers,
                                             const VkDeviceSize* offsets) {
  {
    BF_LOCK;
    for (uint32_t k = 0; k < count && first + k < 32; ++k) of(cmd).vertices[first + k] = {g_buffers.find(buffers[k]), offsets[k]};
  }
  g_next.CmdBindVertexBuffers(cmd, first, count, buffers, offsets);
}
BF_CALL void VKAPI_CALL CmdBindIndexBuffer(VkCommandBuffer cmd, VkBuffer buffer, VkDeviceSize offset, VkIndexType type) {
  {
    BF_LOCK;
    of(cmd).indices = {g_buffers.find(buffer), offset}, of(cmd).index_bytes = type == VK_INDEX_TYPE_UINT32 ? 4 : 2;
  }
  g_next.CmdBindIndexBuffer(cmd, buffer, offset, type);
}
#define BF_STATE(name, bit, args, pass)                             \
  BF_CALL void VKAPI_CALL name args {                               \
    {                                                               \
      BF_LOCK;                                                      \
      Commands& c = of(cmd);                                        \
      c.states |= 1u << bit, c.fits[0] = nullptr;                   \
    }                                                               \
    g_next.name pass;                                               \
  }
BF_STATE(CmdSetViewport, VK_DYNAMIC_STATE_VIEWPORT, (VkCommandBuffer cmd, uint32_t f, uint32_t n, const VkViewport* v), (cmd, f, n, v))
BF_STATE(CmdSetScissor, VK_DYNAMIC_STATE_SCISSOR, (VkCommandBuffer cmd, uint32_t f, uint32_t n, const VkRect2D* v), (cmd, f, n, v))
BF_STATE(CmdSetLineWidth, VK_DYNAMIC_STATE_LINE_WIDTH, (VkCommandBuffer cmd, float v), (cmd, v))
BF_STATE(CmdSetDepthBias, VK_DYNAMIC_STATE_DEPTH_BIAS, (VkCommandBuffer cmd, float a, float b, float s), (cmd, a, b, s))
BF_STATE(CmdSetBlendConstants, VK_DYNAMIC_STATE_BLEND_CONSTANTS, (VkCommandBuffer cmd, const float v[4]), (cmd, v))
BF_STATE(CmdSetDepthBounds, VK_DYNAMIC_STATE_DEPTH_BOUNDS, (VkCommandBuffer cmd, float a, float b), (cmd, a, b))
BF_STATE(CmdSetStencilCompareMask, VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK, (VkCommandBuffer cmd, VkStencilFaceFlags f, uint32_t v), (cmd, f, v))
BF_STATE(CmdSetStencilWriteMask, VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, (VkCommandBuffer cmd, VkStencilFaceFlags f, uint32_t v), (cmd, f, v))
BF_STATE(CmdSetStencilReference, VK_DYNAMIC_STATE_STENCIL_REFERENCE, (VkCommandBuffer cmd, VkStencilFaceFlags f, uint32_t v), (cmd, f, v))
#define BF_LOOK(name, compute, args, pass, more)                    \
  BF_CALL void VKAPI_CALL name args {                               \
    {                                                               \
      BF_LOCK;                                                      \
      Commands& c = of(cmd);                                        \
      const char* const what = "vk" #name;                          \
      look(c, compute, what);                                       \
      more;                                                         \
      if (compute) outside(c, what), c.seen.clear();                \
    }                                                               \
    g_next.name pass;                                               \
  }
BF_LOOK(CmdDraw, false, (VkCommandBuffer cmd, uint32_t v, uint32_t i, uint32_t fv, uint32_t fi), (cmd, v, i, fv, fi), look_vertices(c, what))
BF_LOOK(CmdDrawIndexed, false, (VkCommandBuffer cmd, uint32_t n, uint32_t i, uint32_t fi, int32_t o, uint32_t f), (cmd, n, i, fi, o, f),
        (look_vertices(c, what), look_indices(c, what, fi, n)))
BF_LOOK(CmdDrawIndirect, false, (VkCommandBuffer cmd, VkBuffer b, VkDeviceSize o, uint32_t n, uint32_t s), (cmd, b, o, n, s),
        (look_vertices(c, what), look_indirect(c, what, b, o, n ? VkDeviceSize(n - 1) * s + 16 : 0)))
BF_LOOK(CmdDrawIndexedIndirect, false, (VkCommandBuffer cmd, VkBuffer b, VkDeviceSize o, uint32_t n, uint32_t s), (cmd, b, o, n, s),
        (look_vertices(c, what), look_indices(c, what, 0, ~0u), look_indirect(c, what, b, o, n ? VkDeviceSize(n - 1) * s + 20 : 0)))
BF_LOOK(CmdDispatch, true, (VkCommandBuffer cmd, uint32_t x, uint32_t y, uint32_t z), (cmd, x, y, z), (void)0)
BF_LOOK(CmdDispatchIndirect, true, (VkCommandBuffer cmd, VkBuffer b, VkDeviceSize o), (cmd, b, o), look_indirect(c, what, b, o, 12))

void begin_sub(Commands& c, uint32_t trace) {
  const Pass& pass = *c.pass;
  const Pass::Sub& sub = pass.subs[c.sub];
  c.now = targets_of(pass, c.sub), c.fits[0] = nullptr, c.in_place = 0;
  const std::vector<VkImageLayout> now = pass.layouts(c.sub);
  const std::vector<VkImageLayout> was = c.sub ? pass.layouts(c.sub - 1) : std::vector<VkImageLayout>();
  // Without a dependency of its own the pass waits for nothing before it.
  Stages src = c.sub ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
  Stages dst = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
  Access src_access = 0, dst_access = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
  for (const VkSubpassDependency& x : pass.dependencies) {
    if (x.dstSubpass != c.sub || x.srcSubpass == x.dstSubpass) continue;
    add_for_all(c, x.srcStageMask, x.srcAccessMask, x.dstStageMask, x.dstAccessMask, trace);
    src = x.srcStageMask, dst = x.dstStageMask, src_access = x.srcAccessMask, dst_access = x.dstAccessMask;
  }
  for (size_t k = 0; k < pass.attachments.size(); ++k) {
    const View* v = target_of(c, k);
    if (!v || now[k] == VK_IMAGE_LAYOUT_UNDEFINED) continue;
    const VkImageLayout from = c.sub ? was[k] : pass.attachments[k].initialLayout;
    if (from != now[k] && !(c.sub && from == VK_IMAGE_LAYOUT_UNDEFINED))
      add_change(c, "the begin of a render pass", v->image, v->range, from, now[k], src, src_access, dst, dst_access, trace);
    const bool in_place = names(sub.input, uint32_t(k));
    if (in_place)
      add_use(c, "a target read in place", v->image, v->range, now[k], VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_INPUT_ATTACHMENT_READ_BIT, trace);
    if (in_place && !names(sub.color, uint32_t(k)) && sub.depth.attachment != k) continue;
    draw_into(c, "the begin of a render pass", v, now[k], c.sub || pass.attachments[k].loadOp == VK_ATTACHMENT_LOAD_OP_LOAD, trace);
    if (in_place) c.events.back().in_place = true;
  }
  c.seen.clear();
}
BF_CALL void VKAPI_CALL CmdBeginRenderPass(VkCommandBuffer cmd, const VkRenderPassBeginInfo* info, VkSubpassContents contents) {
  {
    BF_LOCK;
    Commands& c = of(cmd);
    const uint32_t trace = here();
    outside(c, "vkCmdBeginRenderPass");
    c.in_pass = true, c.sub = 0, c.pass = g_passes.find(info->renderPass), c.targets = g_framebuffers.find(info->framebuffer);
    if (c.pass && c.targets) begin_sub(c, trace);
  }
  g_next.CmdBeginRenderPass(cmd, info, contents);
}
BF_CALL void VKAPI_CALL CmdNextSubpass(VkCommandBuffer cmd, VkSubpassContents contents) {
  {
    BF_LOCK;
    Commands& c = of(cmd);
    if (c.pass && c.targets && c.sub + 1 < c.pass->subs.size()) ++c.sub, begin_sub(c, here());
  }
  g_next.CmdNextSubpass(cmd, contents);
}
BF_CALL void VKAPI_CALL CmdEndRenderPass(VkCommandBuffer cmd) {
  {
    BF_LOCK;
    Commands& c = of(cmd);
    if (c.pass && c.targets) {
      const uint32_t trace = here();
      const std::vector<VkImageLayout> was = c.pass->layouts(c.sub);
      Stages src = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, dst = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
      Access src_access = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, dst_access = 0;
      for (const VkSubpassDependency& x : c.pass->dependencies) {
        if (x.dstSubpass != VK_SUBPASS_EXTERNAL || x.srcSubpass != c.sub) continue;
        add_for_all(c, x.srcStageMask, x.srcAccessMask, x.dstStageMask, x.dstAccessMask, trace);
        src = x.srcStageMask, dst = x.dstStageMask, src_access = x.srcAccessMask, dst_access = x.dstAccessMask;
      }
      for (size_t k = 0; k < c.pass->attachments.size(); ++k) {
        const VkAttachmentDescription& a = c.pass->attachments[k];
        const VkImageLayout from = was[k] == VK_IMAGE_LAYOUT_UNDEFINED ? a.initialLayout : was[k];
        if (const View* v = target_of(c, k); v && a.storeOp == VK_ATTACHMENT_STORE_OP_DONT_CARE) add_drop(c, v, trace);
        if (const View* v = target_of(c, k); v && from != a.finalLayout)
          add_change(c, "the end of a render pass", v->image, v->range, from, a.finalLayout, src, src_access, dst, dst_access, trace);
      }
    }
    c.in_pass = false, c.pass = nullptr, c.targets = nullptr, c.seen.clear();
  }
  g_next.CmdEndRenderPass(cmd);
}
void begin_rendering(VkCommandBuffer cmd, const VkRenderingInfo* info) {
  BF_LOCK;
  Commands& c = of(cmd);
  const uint32_t trace = here();
  outside(c, "vkCmdBeginRendering");
  c.in_pass = true, c.pass = nullptr, c.now = {}, c.fits[0] = nullptr;
  auto format = [&](const VkRenderingAttachmentInfo* a) {
    const View* v = a ? g_views.find(a->imageView) : nullptr;
    if (v && v->image) c.now.samples = v->image->info.samples;
    return v ? v->format : VK_FORMAT_UNDEFINED;
  };
  for (uint32_t k = 0; k < info->colorAttachmentCount; ++k) c.now.color.push_back(format(&info->pColorAttachments[k]));
  c.now.depth = format(info->pDepthAttachment), c.now.stencil = format(info->pStencilAttachment);
  auto one = [&](const VkRenderingAttachmentInfo& a) {
    if (const View* v = g_views.find(a.imageView); v && v->image) {
      draw_into(c, "vkCmdBeginRendering", v, a.imageLayout, a.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD, trace);
      if (a.storeOp == VK_ATTACHMENT_STORE_OP_DONT_CARE) c.dropped.push_back(v);
    }
    if (const View* v = g_views.find(a.resolveImageView); v && v->image && a.resolveMode != VK_RESOLVE_MODE_NONE)
      draw_into(c, "vkCmdBeginRendering, a resolve", v, a.resolveImageLayout, false, trace);
  };
  for (uint32_t k = 0; k < info->colorAttachmentCount; ++k) one(info->pColorAttachments[k]);
  if (info->pDepthAttachment) one(*info->pDepthAttachment);
  else if (info->pStencilAttachment) one(*info->pStencilAttachment);
  c.seen.clear();
}
void end_rendering(VkCommandBuffer cmd) {
  BF_LOCK;
  Commands& c = of(cmd);
  for (const View* v : c.dropped) add_drop(c, v, here());
  c.in_pass = false, c.seen.clear(), c.dropped.clear();
}
BF_CALL void VKAPI_CALL CmdBeginRendering(VkCommandBuffer cmd, const VkRenderingInfo* info) {
  begin_rendering(cmd, info);
  g_next.CmdBeginRendering(cmd, info);
}
BF_CALL void VKAPI_CALL CmdBeginRenderingKHR(VkCommandBuffer cmd, const VkRenderingInfo* info) {
  begin_rendering(cmd, info);
  g_next.CmdBeginRenderingKHR(cmd, info);
}
BF_CALL void VKAPI_CALL CmdEndRendering(VkCommandBuffer cmd) {
  end_rendering(cmd);
  g_next.CmdEndRendering(cmd);
}
BF_CALL void VKAPI_CALL CmdEndRenderingKHR(VkCommandBuffer cmd) {
  end_rendering(cmd);
  g_next.CmdEndRenderingKHR(cmd);
}

BF_CALL void VKAPI_CALL CmdPipelineBarrier(VkCommandBuffer cmd, VkPipelineStageFlags src, VkPipelineStageFlags dst,
                                           VkDependencyFlags flags, uint32_t memories, const VkMemoryBarrier* memory,
                                           uint32_t buffers, const VkBufferMemoryBarrier* buffer, uint32_t images,
                                           const VkImageMemoryBarrier* image) {
  {
    BF_LOCK;
    Commands& c = of(cmd);
    const uint32_t trace = here();
    outside(c, "vkCmdPipelineBarrier");
    auto fits = [&](Access from, Access to) {
      if (const Access over = from & ~possible(src))
        g_report.found("place", nullptr, trace, 0, "a barrier's first access 0x%x can be made by none of its stages 0x%x", over, src);
      if (const Access over = to & ~possible(dst))
        g_report.found("place", nullptr, trace, 0, "a barrier's second access 0x%x can be made by none of its stages 0x%x", over, dst);
    };
    Access from = 0, to = 0;
    for (uint32_t k = 0; k < memories; ++k) {
      from |= memory[k].srcAccessMask, to |= memory[k].dstAccessMask;
      fits(memory[k].srcAccessMask, memory[k].dstAccessMask);
    }
    add_for_all(c, src, from, dst, to, trace);
    for (uint32_t k = 0; k < buffers; ++k) {
      const VkBufferMemoryBarrier& b = buffer[k];
      fits(b.srcAccessMask, b.dstAccessMask);
      Event e{Does::kChange};
      e.what = "a barrier", e.buffer = g_buffers.find(b.buffer), e.begin = b.offset, e.trace = trace;
      e.end = b.size == VK_WHOLE_SIZE ? ~VkDeviceSize(0) : b.offset + b.size;
      e.stages = src, e.access = b.srcAccessMask, e.dst = dst, e.dst_access = b.dstAccessMask;
      if (e.buffer) c.events.push_back(e);
    }
    for (uint32_t k = 0; k < images; ++k) {
      const VkImageMemoryBarrier& b = image[k];
      fits(b.srcAccessMask, b.dstAccessMask);
      Image* i = g_images.find(b.image);
      if (!i) continue;
      switch (b.newLayout) {
        case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL: check_usage(i, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, "a barrier", trace); break;
        case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
          check_usage(i, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, "a barrier", trace);
          break;
        case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
          check_usage(i, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT, "a barrier", trace);
          break;
        case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL: check_usage(i, VK_IMAGE_USAGE_TRANSFER_SRC_BIT, "a barrier", trace); break;
        case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL: check_usage(i, VK_IMAGE_USAGE_TRANSFER_DST_BIT, "a barrier", trace); break;
        default: break;
      }
      const VkImageSubresourceRange& r = b.subresourceRange;
      const VkImageAspectFlags both = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
      if (i->info.format >= VK_FORMAT_D16_UNORM_S8_UINT && i->info.format <= VK_FORMAT_D32_SFLOAT_S8_UINT &&
          b.oldLayout != b.newLayout && (r.aspectMask & both) != both)
        g_report.found("place", i, trace, 0, "a barrier changes the layout of the depth or the stencil alone (aspects 0x%x)", r.aspectMask);
      if ((r.levelCount != VK_REMAINING_MIP_LEVELS && r.baseMipLevel + r.levelCount > i->mips()) ||
          (i->info.imageType != VK_IMAGE_TYPE_3D && r.layerCount != VK_REMAINING_ARRAY_LAYERS && r.baseArrayLayer + r.layerCount > i->layers()))
        g_report.found("place", i, trace, 0, "a barrier names levels or layers that the picture has not");
      add_change(c, "a barrier", i, r, b.oldLayout, b.newLayout, src, b.srcAccessMask, dst, b.dstAccessMask, trace);
    }
    c.seen.clear();
  }
  if (!g_paint) return g_next.CmdPipelineBarrier(cmd, src, dst, flags, memories, memory, buffers, buffer, images, image);
  // Each picture that comes from UNDEFINED takes a way round: to be cleared first, then to the layout that was asked for.
  std::vector<VkImageMemoryBarrier> first(image, image + images), second;
  std::vector<VkFormat> formats;
  {
    BF_LOCK;
    const uint32_t family = of(cmd).family;
    const VkQueueFlags can = family < g_families.size() ? g_families[family].queueFlags : 0;
    for (VkImageMemoryBarrier& b : first) {
      const Image* i = g_images.find(b.image);
      if (b.oldLayout != VK_IMAGE_LAYOUT_UNDEFINED || b.srcQueueFamilyIndex != b.dstQueueFamilyIndex || !i || !painted(i->info)) continue;
      if (!(can & (is_depth(i->info.format) ? VK_QUEUE_GRAPHICS_BIT : VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT))) continue;
      second.push_back(b), formats.push_back(i->info.format);
      second.back().oldLayout = b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      second.back().srcAccessMask = b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    }
    if (!second.empty()) g_report.inventory["painted"] += second.size();
  }
  g_next.CmdPipelineBarrier(cmd, src, second.empty() ? dst : dst | VK_PIPELINE_STAGE_TRANSFER_BIT, flags, memories, memory, buffers, buffer,
                            images, first.data());
  if (second.empty()) return;
  for (size_t k = 0; k < second.size(); ++k) paint(cmd, second[k], formats[k]);
  g_next.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, dst, flags, 0, nullptr, 0, nullptr, uint32_t(second.size()), second.data());
}

// A copy's side: the parts of all its regions, each once.
template <class Region>
void copies(Commands& c, const char* what, VkImage handle, VkImageLayout layout, uint32_t count, const Region* regions,
            VkImageSubresourceLayers Region::*part, bool write, uint32_t trace) {
  outside(c, what);
  Image* i = g_images.find(handle);
  if (!i) return;
  check_usage(i, write ? VK_IMAGE_USAGE_TRANSFER_DST_BIT : VK_IMAGE_USAGE_TRANSFER_SRC_BIT, what, trace);
  std::unordered_set<uint64_t> done;
  for (uint32_t k = 0; k < count; ++k) {
    const VkImageSubresourceLayers& l = regions[k].*part;
    if (!done.insert(uint64_t(l.mipLevel) << 40 | uint64_t(l.baseArrayLayer) << 16 | (l.layerCount & 0xFFFF)).second) continue;
    add_use(c, what, i, {l.aspectMask, l.mipLevel, 1, l.baseArrayLayer, l.layerCount}, layout, VK_PIPELINE_STAGE_TRANSFER_BIT,
            write ? VK_ACCESS_TRANSFER_WRITE_BIT : VK_ACCESS_TRANSFER_READ_BIT, trace);
  }
  c.seen.clear();
}
BF_CALL void VKAPI_CALL CmdCopyImage(VkCommandBuffer cmd, VkImage src, VkImageLayout sl, VkImage dst, VkImageLayout dl,
                                     uint32_t n, const VkImageCopy* r) {
  {
    BF_LOCK;
    const uint32_t trace = here();
    copies(of(cmd), "vkCmdCopyImage's source", src, sl, n, r, &VkImageCopy::srcSubresource, false, trace);
    copies(of(cmd), "vkCmdCopyImage's target", dst, dl, n, r, &VkImageCopy::dstSubresource, true, trace);
  }
  g_next.CmdCopyImage(cmd, src, sl, dst, dl, n, r);
}
BF_CALL void VKAPI_CALL CmdBlitImage(VkCommandBuffer cmd, VkImage src, VkImageLayout sl, VkImage dst, VkImageLayout dl,
                                     uint32_t n, const VkImageBlit* r, VkFilter filter) {
  {
    BF_LOCK;
    const uint32_t trace = here();
    copies(of(cmd), "vkCmdBlitImage's source", src, sl, n, r, &VkImageBlit::srcSubresource, false, trace);
    copies(of(cmd), "vkCmdBlitImage's target", dst, dl, n, r, &VkImageBlit::dstSubresource, true, trace);
  }
  g_next.CmdBlitImage(cmd, src, sl, dst, dl, n, r, filter);
}
BF_CALL void VKAPI_CALL CmdResolveImage(VkCommandBuffer cmd, VkImage src, VkImageLayout sl, VkImage dst, VkImageLayout dl,
                                        uint32_t n, const VkImageResolve* r) {
  {
    BF_LOCK;
    const uint32_t trace = here();
    copies(of(cmd), "vkCmdResolveImage's source", src, sl, n, r, &VkImageResolve::srcSubresource, false, trace);
    copies(of(cmd), "vkCmdResolveImage's target", dst, dl, n, r, &VkImageResolve::dstSubresource, true, trace);
  }
  g_next.CmdResolveImage(cmd, src, sl, dst, dl, n, r);
}
// The bytes of a copy between a buffer and a picture, from the region's own offset on. 0 for a format that is not here.
VkDeviceSize copy_bytes(const Image* i, const VkBufferImageCopy& r) {
  static constexpr struct {
    int last;
    uint32_t bytes, side;
  } kFormats[] = {{0, 0, 1},   {1, 1, 1},   {8, 2, 1},   {15, 1, 1},   {22, 2, 1},   {36, 3, 1},  {69, 4, 1},  {76, 2, 1},
                  {83, 4, 1},  {90, 6, 1},  {97, 8, 1},  {100, 4, 1},  {103, 8, 1},  {106, 12, 1}, {109, 16, 1}, {121, 0, 1},
                  {123, 4, 1}, {124, 2, 1}, {126, 4, 1}, {127, 1, 1},  {128, 2, 1},  {130, 4, 1}, {134, 8, 4}, {138, 16, 4},
                  {140, 8, 4}, {146, 16, 4}};
  uint32_t bytes = 0, side = 1;
  for (const auto& f : kFormats)
    if (int(i->info.format) <= f.last) {
      bytes = f.bytes, side = f.side;
      break;
    }
  if (r.imageSubresource.aspectMask == VK_IMAGE_ASPECT_STENCIL_BIT) bytes = 1;
  if (!bytes || !r.imageExtent.width || !r.imageExtent.height) return 0;
  auto blocks = [&](uint32_t n) { return VkDeviceSize((n + side - 1) / side); };
  const VkDeviceSize row = blocks(std::max(r.bufferRowLength, r.imageExtent.width));
  const VkDeviceSize slice = row * blocks(std::max(r.bufferImageHeight, r.imageExtent.height));
  const VkDeviceSize slices = VkDeviceSize(std::max(r.imageExtent.depth, 1u)) * std::max(r.imageSubresource.layerCount, 1u);
  return bytes * ((slices - 1) * slice + (blocks(r.imageExtent.height) - 1) * row + blocks(r.imageExtent.width));
}
void picture_copy(Commands& c, const char* what, VkBuffer buffer, VkImage image, uint32_t n, const VkBufferImageCopy* r, bool write) {
  const Image* i = g_images.find(image);
  Buffer* b = g_buffers.find(buffer);
  for (uint32_t k = 0; i && k < n; ++k)
    touch(c, what, b, r[k].bufferOffset, r[k].bufferOffset + copy_bytes(i, r[k]),
          write ? VK_BUFFER_USAGE_TRANSFER_DST_BIT : VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
          write ? VK_ACCESS_TRANSFER_WRITE_BIT : VK_ACCESS_TRANSFER_READ_BIT);
}
void buffer_write(VkCommandBuffer cmd, const char* what, VkBuffer buffer, VkDeviceSize begin, VkDeviceSize bytes) {
  BF_LOCK;
  Commands& c = of(cmd);
  outside(c, what);
  Buffer* b = g_buffers.find(buffer);
  if (b) touch(c, what, b, begin, bytes == VK_WHOLE_SIZE ? b->size : begin + bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  c.seen.clear();
}
BF_CALL void VKAPI_CALL CmdCopyBuffer(VkCommandBuffer cmd, VkBuffer src, VkBuffer dst, uint32_t n, const VkBufferCopy* r) {
  {
    BF_LOCK;
    Commands& c = of(cmd);
    outside(c, "vkCmdCopyBuffer");
    Buffer *from = g_buffers.find(src), *to = g_buffers.find(dst);
    for (uint32_t k = 0; k < n; ++k)
      touch(c, "vkCmdCopyBuffer's source", from, r[k].srcOffset, r[k].srcOffset + r[k].size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    for (uint32_t k = 0; k < n; ++k)
      touch(c, "vkCmdCopyBuffer's target", to, r[k].dstOffset, r[k].dstOffset + r[k].size, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    c.seen.clear();
  }
  g_next.CmdCopyBuffer(cmd, src, dst, n, r);
}
BF_CALL void VKAPI_CALL CmdFillBuffer(VkCommandBuffer cmd, VkBuffer dst, VkDeviceSize offset, VkDeviceSize size, uint32_t data) {
  buffer_write(cmd, "vkCmdFillBuffer", dst, offset, size);
  g_next.CmdFillBuffer(cmd, dst, offset, size, data);
}
BF_CALL void VKAPI_CALL CmdUpdateBuffer(VkCommandBuffer cmd, VkBuffer dst, VkDeviceSize offset, VkDeviceSize size, const void* data) {
  buffer_write(cmd, "vkCmdUpdateBuffer", dst, offset, size);
  g_next.CmdUpdateBuffer(cmd, dst, offset, size, data);
}
BF_CALL void VKAPI_CALL CmdCopyQueryPoolResults(VkCommandBuffer cmd, VkQueryPool pool, uint32_t first, uint32_t count, VkBuffer dst,
                                                VkDeviceSize offset, VkDeviceSize stride, VkQueryResultFlags flags) {
  buffer_write(cmd, "vkCmdCopyQueryPoolResults", dst, offset, count ? (count - 1) * stride + (flags & VK_QUERY_RESULT_64_BIT ? 8 : 4) : 0);
  g_next.CmdCopyQueryPoolResults(cmd, pool, first, count, dst, offset, stride, flags);
}
BF_CALL void VKAPI_CALL CmdCopyBufferToImage(VkCommandBuffer cmd, VkBuffer buffer, VkImage image, VkImageLayout layout,
                                             uint32_t n, const VkBufferImageCopy* r) {
  {
    BF_LOCK;
    picture_copy(of(cmd), "vkCmdCopyBufferToImage's source", buffer, image, n, r, false);
    copies(of(cmd), "vkCmdCopyBufferToImage", image, layout, n, r, &VkBufferImageCopy::imageSubresource, true, here());
  }
  g_next.CmdCopyBufferToImage(cmd, buffer, image, layout, n, r);
}
BF_CALL void VKAPI_CALL CmdCopyImageToBuffer(VkCommandBuffer cmd, VkImage image, VkImageLayout layout, VkBuffer buffer,
                                             uint32_t n, const VkBufferImageCopy* r) {
  {
    BF_LOCK;
    copies(of(cmd), "vkCmdCopyImageToBuffer", image, layout, n, r, &VkBufferImageCopy::imageSubresource, false, here());
    picture_copy(of(cmd), "vkCmdCopyImageToBuffer's target", buffer, image, n, r, true);
  }
  g_next.CmdCopyImageToBuffer(cmd, image, layout, buffer, n, r);
}
void clears(VkCommandBuffer cmd, const char* what, VkImage image, VkImageLayout layout, uint32_t n, const VkImageSubresourceRange* r) {
  BF_LOCK;
  Commands& c = of(cmd);
  const uint32_t trace = here();
  outside(c, what);
  if (Image* i = g_images.find(image)) {
    check_usage(i, VK_IMAGE_USAGE_TRANSFER_DST_BIT, what, trace);
    for (uint32_t k = 0; k < n; ++k)
      add_use(c, what, i, r[k], layout, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, trace);
  }
  c.seen.clear();
}
BF_CALL void VKAPI_CALL CmdClearColorImage(VkCommandBuffer cmd, VkImage image, VkImageLayout layout, const VkClearColorValue* v,
                                           uint32_t n, const VkImageSubresourceRange* r) {
  clears(cmd, "vkCmdClearColorImage", image, layout, n, r);
  g_next.CmdClearColorImage(cmd, image, layout, v, n, r);
}
BF_CALL void VKAPI_CALL CmdClearDepthStencilImage(VkCommandBuffer cmd, VkImage image, VkImageLayout layout,
                                                  const VkClearDepthStencilValue* v, uint32_t n, const VkImageSubresourceRange* r) {
  clears(cmd, "vkCmdClearDepthStencilImage", image, layout, n, r);
  g_next.CmdClearDepthStencilImage(cmd, image, layout, v, n, r);
}

// ---------------------------------------------------------------------------------------------------------------------
// What is submitted and shown.

// What tells the program that a submit has ended: a timeline semaphore at a value, or a fence.
struct Signal {
  VkSemaphore semaphore;
  uint64_t value;
  VkFence fence;
  uint64_t submit;
};
auto& g_signals = *new std::vector<Signal>;

template <class Is>
void ended(Is is) {
  std::erase_if(g_signals, [&](const Signal& s) {
    if (!is(s)) return false;
    g_order.done = std::max(g_order.done, s.submit);
    return true;
  });
}
void semaphores_at(uint32_t n, const VkSemaphore* semaphores, const uint64_t* values) {
  BF_LOCK;
  for (uint32_t k = 0; k < n; ++k)
    ended([&](const Signal& s) { return s.semaphore && s.semaphore == semaphores[k] && s.value <= values[k]; });
}
BF_CALL VkResult VKAPI_CALL WaitSemaphores(VkDevice d, const VkSemaphoreWaitInfo* info, uint64_t timeout) {
  const VkResult r = g_next.WaitSemaphores(d, info, timeout);
  if (r == VK_SUCCESS && (info->semaphoreCount == 1 || !(info->flags & VK_SEMAPHORE_WAIT_ANY_BIT)))
    semaphores_at(info->semaphoreCount, info->pSemaphores, info->pValues);
  return r;
}
BF_CALL VkResult VKAPI_CALL WaitSemaphoresKHR(VkDevice d, const VkSemaphoreWaitInfo* info, uint64_t timeout) {
  const VkResult r = g_next.WaitSemaphoresKHR(d, info, timeout);
  if (r == VK_SUCCESS && (info->semaphoreCount == 1 || !(info->flags & VK_SEMAPHORE_WAIT_ANY_BIT)))
    semaphores_at(info->semaphoreCount, info->pSemaphores, info->pValues);
  return r;
}
BF_CALL VkResult VKAPI_CALL GetSemaphoreCounterValue(VkDevice d, VkSemaphore semaphore, uint64_t* value) {
  const VkResult r = g_next.GetSemaphoreCounterValue(d, semaphore, value);
  if (r == VK_SUCCESS) semaphores_at(1, &semaphore, value);
  return r;
}
BF_CALL VkResult VKAPI_CALL GetSemaphoreCounterValueKHR(VkDevice d, VkSemaphore semaphore, uint64_t* value) {
  const VkResult r = g_next.GetSemaphoreCounterValueKHR(d, semaphore, value);
  if (r == VK_SUCCESS) semaphores_at(1, &semaphore, value);
  return r;
}
BF_CALL VkResult VKAPI_CALL WaitForFences(VkDevice d, uint32_t n, const VkFence* fences, VkBool32 all, uint64_t timeout) {
  const VkResult r = g_next.WaitForFences(d, n, fences, all, timeout);
  if (r != VK_SUCCESS || (n > 1 && !all)) return r;
  BF_LOCK;
  for (uint32_t k = 0; k < n; ++k) ended([&](const Signal& s) { return s.fence == fences[k]; });
  return r;
}
BF_CALL VkResult VKAPI_CALL GetFenceStatus(VkDevice d, VkFence fence) {
  const VkResult r = g_next.GetFenceStatus(d, fence);
  if (r != VK_SUCCESS) return r;
  BF_LOCK;
  ended([&](const Signal& s) { return s.fence == fence; });
  return r;
}
// (Whoever waits for a queue has no other one at work: ours is copies in front of the graphics queue.)
BF_CALL VkResult VKAPI_CALL QueueWaitIdle(VkQueue q) {
  const VkResult r = g_next.QueueWaitIdle(q);
  BF_LOCK;
  ended([](const Signal&) { return true; }), g_order.done = g_order.submit;
  return r;
}
BF_CALL VkResult VKAPI_CALL DeviceWaitIdle(VkDevice d) {
  const VkResult r = g_next.DeviceWaitIdle(d);
  BF_LOCK;
  ended([](const Signal&) { return true; }), g_order.done = g_order.submit;
  return r;
}

void submitted() {
  ++g_report.submits;
  if (g_order.barriers.size() > 20000) {
    for (const auto& [handle, image] : g_images.map)
      for (Part& p : image->parts) g_order.catch_up(p), p.barriers = 0;
    for (const auto& [handle, buffer] : g_buffers.map) {
      g_order.tidy(*buffer);
      for (Buffer::Written& w : buffer->written) w.part.barriers = 0;
      for (Buffer::Reader& r : buffer->readers) r.barriers = 0;
    }
    g_order.barriers.clear();
  }
  using Clock = std::chrono::steady_clock;
  static Clock::time_point written{};
  if (const auto now = Clock::now(); now - written > std::chrono::seconds(4)) written = now, g_report.write();
}
BF_CALL VkResult VKAPI_CALL QueueSubmit(VkQueue q, uint32_t n, const VkSubmitInfo* info, VkFence fence) {
  {
    BF_LOCK;
    ++g_order.submit;
    if (fence) g_signals.push_back({VK_NULL_HANDLE, 0, fence, g_order.submit});
    for (uint32_t k = 0; k < n; ++k) {
      Stages stages = 0;
      for (uint32_t w = 0; w < info[k].waitSemaphoreCount; ++w) stages |= info[k].pWaitDstStageMask[w];
      if (stages) g_order.waited(stages);
      for (uint32_t w = 0; w < info[k].commandBufferCount; ++w) g_order.run(of(info[k].pCommandBuffers[w]).events);
      for (auto* p = static_cast<const VkBaseInStructure*>(info[k].pNext); p; p = p->pNext) {
        if (p->sType != VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO) continue;
        const auto* t = reinterpret_cast<const VkTimelineSemaphoreSubmitInfo*>(p);
        for (uint32_t s = 0; s < info[k].signalSemaphoreCount && s < t->signalSemaphoreValueCount; ++s)
          if (t->pSignalSemaphoreValues[s])
            g_signals.push_back({info[k].pSignalSemaphores[s], t->pSignalSemaphoreValues[s], VK_NULL_HANDLE, g_order.submit});
      }
    }
    submitted();
  }
  return g_next.QueueSubmit(q, n, info, fence);
}
void submit2(uint32_t n, const VkSubmitInfo2* info, VkFence fence) {
  BF_LOCK;
  ++g_order.submit;
  if (fence) g_signals.push_back({VK_NULL_HANDLE, 0, fence, g_order.submit});
  for (uint32_t k = 0; k < n; ++k) {
    Stages stages = 0;
    for (uint32_t w = 0; w < info[k].waitSemaphoreInfoCount; ++w) {
      const VkPipelineStageFlags2 mask = info[k].pWaitSemaphoreInfos[w].stageMask;
      stages |= mask >> 32 ? Stages(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT) : Stages(mask);
    }
    if (stages) g_order.waited(stages);
    for (uint32_t w = 0; w < info[k].commandBufferInfoCount; ++w) g_order.run(of(info[k].pCommandBufferInfos[w].commandBuffer).events);
    for (uint32_t s = 0; s < info[k].signalSemaphoreInfoCount; ++s)
      if (info[k].pSignalSemaphoreInfos[s].value)
        g_signals.push_back({info[k].pSignalSemaphoreInfos[s].semaphore, info[k].pSignalSemaphoreInfos[s].value, VK_NULL_HANDLE, g_order.submit});
  }
  submitted();
}
BF_CALL VkResult VKAPI_CALL QueueSubmit2(VkQueue q, uint32_t n, const VkSubmitInfo2* info, VkFence fence) {
  submit2(n, info, fence);
  return g_next.QueueSubmit2(q, n, info, fence);
}
BF_CALL VkResult VKAPI_CALL QueueSubmit2KHR(VkQueue q, uint32_t n, const VkSubmitInfo2* info, VkFence fence) {
  submit2(n, info, fence);
  return g_next.QueueSubmit2KHR(q, n, info, fence);
}
BF_CALL VkResult VKAPI_CALL QueuePresentKHR(VkQueue q, const VkPresentInfoKHR* info) {
  {
    BF_LOCK;
    ++g_report.frames;
    for (uint32_t k = 0; k < info->swapchainCount; ++k) {
      const auto it = g_chains.find(info->pSwapchains[k]);
      if (it == g_chains.end() || info->pImageIndices[k] >= it->second.size()) continue;
      if (Image* i = g_images.find(it->second[info->pImageIndices[k]]); i && i->parts[0].layout != VK_IMAGE_LAYOUT_PRESENT_SRC_KHR)
        g_report.found("layout", i, here(), i->parts[0].trace, "vkQueuePresentKHR: the picture is in %s", layout_name(i->parts[0].layout));
    }
  }
  return g_next.QueuePresentKHR(q, info);
}
BF_CALL VkResult VKAPI_CALL SetDebugUtilsObjectNameEXT(VkDevice d, const VkDebugUtilsObjectNameInfoEXT* info) {
  {
    BF_LOCK;
    if (info->objectType == VK_OBJECT_TYPE_IMAGE && info->pObjectName)
      if (Image* i = g_images.find(reinterpret_cast<VkImage>(info->objectHandle))) i->name = info->pObjectName;
    if (info->objectType == VK_OBJECT_TYPE_BUFFER && info->pObjectName)
      if (Buffer* b = g_buffers.find(reinterpret_cast<VkBuffer>(info->objectHandle))) b->name = info->pObjectName;
  }
  return g_next.SetDebugUtilsObjectNameEXT ? g_next.SetDebugUtilsObjectNameEXT(d, info) : VK_SUCCESS;
}
BF_CALL void VKAPI_CALL DestroyDevice(VkDevice d, const VkAllocationCallbacks* a) {
  {
    BF_LOCK;
    g_report.write();
  }
  g_next.DestroyDevice(d, a);
}

// ---------------------------------------------------------------------------------------------------------------------
// The way into the chain of layers.

template <class Link, VkStructureType kType>
Link* link_of(const void* next) {
  auto* link = static_cast<Link*>(const_cast<void*>(next));
  while (link && !(link->sType == kType && link->function == VK_LAYER_LINK_INFO)) link = static_cast<Link*>(const_cast<void*>(link->pNext));
  return link && link->u.pLayerInfo ? link : nullptr;
}
BF_CALL VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo* info, const VkAllocationCallbacks* a, VkInstance* out) {
  auto* link = link_of<VkLayerInstanceCreateInfo, VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO>(info->pNext);
  if (!link) return VK_ERROR_INITIALIZATION_FAILED;
  g_instance_next = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
  link->u.pLayerInfo = link->u.pLayerInfo->pNext;
  const auto create = reinterpret_cast<PFN_vkCreateInstance>(g_instance_next(VK_NULL_HANDLE, "vkCreateInstance"));
  const VkResult r = create ? create(info, a, out) : VK_ERROR_INITIALIZATION_FAILED;
  if (r == VK_SUCCESS) g_instance = *out;
  return r;
}
BF_CALL VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo* info, const VkAllocationCallbacks* a,
                                         VkDevice* out) {
  auto* link = link_of<VkLayerDeviceCreateInfo, VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO>(info->pNext);
  if (!link) return VK_ERROR_INITIALIZATION_FAILED;
  const PFN_vkGetInstanceProcAddr next = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
  const PFN_vkGetDeviceProcAddr next_device = link->u.pLayerInfo->pfnNextGetDeviceProcAddr;
  link->u.pLayerInfo = link->u.pLayerInfo->pNext;
  const auto create = reinterpret_cast<PFN_vkCreateDevice>(next(VK_NULL_HANDLE, "vkCreateDevice"));
  if (!create) return VK_ERROR_INITIALIZATION_FAILED;
  const VkResult r = create(physical, info, a, out);
  if (r != VK_SUCCESS) return r;
  BF_LOCK;
  g_next.get = next_device;
#define BF_LOAD(name) g_next.name = reinterpret_cast<PFN_vk##name>(next_device(*out, "vk" #name));
  BF_NEXT(BF_LOAD)
#undef BF_LOAD
  if (const auto families = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(
          next(g_instance, "vkGetPhysicalDeviceQueueFamilyProperties"))) {
    uint32_t n = 0;
    families(physical, &n, nullptr), g_families.resize(n), families(physical, &n, g_families.data());
  }
  g_features = info->pEnabledFeatures ? *info->pEnabledFeatures : VkPhysicalDeviceFeatures{};
  g_float16 = false;
  for (auto* p = static_cast<const VkBaseInStructure*>(info->pNext); p; p = p->pNext) {
    if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2)
      g_features = reinterpret_cast<const VkPhysicalDeviceFeatures2*>(p)->features;
    if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES)
      g_float16 |= reinterpret_cast<const VkPhysicalDeviceVulkan12Features*>(p)->shaderFloat16 == VK_TRUE;
    if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES)
      g_float16 |= reinterpret_cast<const VkPhysicalDeviceShaderFloat16Int8Features*>(p)->shaderFloat16 == VK_TRUE;
  }
  // The loader loads the layer anew for each instance of a program, and each has a report of its own.
  if (const char* path = std::getenv("BF_RULES_OUT"); path && g_report.path.empty()) {
    const std::string mine = std::string(path) + "." + std::to_string(process_number());
    int n = 1;
    while (std::filesystem::exists(mine + "." + std::to_string(n) + ".tsv")) ++n;
    g_report.path = mine + "." + std::to_string(n) + ".tsv";
    g_report.write();
  }
  return r;
}

PFN_vkVoidFunction ours(const char* name, bool of_device) {
#define BF_OURS(fn)                                                                                   \
  if (!std::strcmp(name, "vk" #fn)) return g_next.fn || !of_device ? reinterpret_cast<PFN_vkVoidFunction>(&fn) : nullptr;
  BF_NEXT(BF_OURS)
#undef BF_OURS
  return nullptr;
}
BF_CALL PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice d, const char* name) {
  if (!std::strcmp(name, "vkGetDeviceProcAddr")) return reinterpret_cast<PFN_vkVoidFunction>(&GetDeviceProcAddr);
  if (const PFN_vkVoidFunction f = ours(name, true)) return f;
  return g_next.get ? g_next.get(d, name) : nullptr;
}
BF_CALL PFN_vkVoidFunction VKAPI_CALL GetInstanceProcAddr(VkInstance i, const char* name) {
  if (!std::strcmp(name, "vkGetInstanceProcAddr")) return reinterpret_cast<PFN_vkVoidFunction>(&GetInstanceProcAddr);
  if (!std::strcmp(name, "vkGetDeviceProcAddr")) return reinterpret_cast<PFN_vkVoidFunction>(&GetDeviceProcAddr);
  if (!std::strcmp(name, "vkCreateInstance")) return reinterpret_cast<PFN_vkVoidFunction>(&CreateInstance);
  if (!std::strcmp(name, "vkCreateDevice")) return reinterpret_cast<PFN_vkVoidFunction>(&CreateDevice);
  if (const PFN_vkVoidFunction f = ours(name, false)) return f;
  return g_instance_next ? g_instance_next(i, name) : nullptr;
}

}  // namespace

extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* v) {
  if (!v || v->loaderLayerInterfaceVersion < 2) return VK_ERROR_INITIALIZATION_FAILED;
  v->loaderLayerInterfaceVersion = 2;
  v->pfnGetInstanceProcAddr = &GetInstanceProcAddr;
  v->pfnGetDeviceProcAddr = &GetDeviceProcAddr;
  v->pfnGetPhysicalDeviceProcAddr = nullptr;
  return VK_SUCCESS;
}
