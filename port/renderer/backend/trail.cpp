#include "trail.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace bf::render::backend {
namespace {

constexpr uint32_t kSteps = 1u << 17;   // kept: some dozens of pictures
constexpr uint32_t kSlots = 4096;       // command buffers
constexpr size_t kGone = 8192;          // objects that are no more
constexpr uint32_t kLines = 40;         // of one command buffer in the log

enum class What : uint8_t { kDraw, kPass, kPassEnd, kDispatch, kCopy, kClear, kUpdate };
const char* what_name(What w) {
  static const char* const names[] = {"draw", "pass begins", "pass ends", "dispatch", "copy", "clear", "fill"};
  return names[size_t(w)];
}

struct Step {
  uint32_t number = 0, slot = 0, a = 0, b = 0;
  uint64_t object = 0;  // the pipeline, or the image
  What what = What::kDraw;
};
struct Buffer {
  uint32_t slot = 0, first = 0, last = 0;
  uint64_t graphics = 0, compute = 0;
};
struct Bound {
  uint64_t size = 0, object = 0;
  VkObjectType type = VK_OBJECT_TYPE_UNKNOWN;
};

struct Trail {
  Functions driver;
  PFN_vkCmdWriteBufferMarkerAMD mark = nullptr;
  VkDevice device = VK_NULL_HANDLE;
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  volatile uint32_t* seen = nullptr;  // of each slot: the step it came to, the step it is done with
  std::atomic<uint32_t> number{0};
  std::vector<Step> steps{kSteps};
  std::mutex buffers_lock;
  std::unordered_map<VkCommandBuffer, std::unique_ptr<Buffer>> buffers;
};
Trail* g_trail = nullptr;  // stays until the process ends: a thread may still hold what it gave
std::atomic<bool> g_on{false};

// The names and the addresses come before the device is whole, and from every thread.
std::mutex g_objects_lock;
std::unordered_map<uint64_t, std::string> g_named;
std::map<uint64_t, Bound> g_bound;
std::deque<std::pair<uint64_t, Bound>> g_gone;

Buffer* of(VkCommandBuffer cmd) {
  thread_local VkCommandBuffer last = VK_NULL_HANDLE;
  thread_local Buffer* found = nullptr;
  if (cmd == last) return found;
  const std::lock_guard<std::mutex> hold(g_trail->buffers_lock);
  std::unique_ptr<Buffer>& b = g_trail->buffers[cmd];
  if (!b) b = std::make_unique<Buffer>(), b->slot = uint32_t(g_trail->buffers.size() - 1);
  last = cmd;
  return found = b.get();
}

template <class Call>
void step(VkCommandBuffer cmd, What what, uint64_t object, uint32_t a, uint32_t b, Call&& call) {
  Trail& t = *g_trail;
  Buffer* const buffer = of(cmd);
  if (buffer->slot >= kSlots || !g_on.load(std::memory_order_relaxed)) return call();
  const uint32_t n = t.number.fetch_add(1, std::memory_order_relaxed) + 1;
  t.steps[n % kSteps] = {n, buffer->slot, a, b, object, what};
  if (!buffer->first) buffer->first = n;
  buffer->last = n;
  t.mark(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, t.buffer, buffer->slot * 8, n);
  call();
  t.mark(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, t.buffer, buffer->slot * 8 + 4, n);
}

VKAPI_ATTR VkResult VKAPI_CALL begin(VkCommandBuffer cmd, const VkCommandBufferBeginInfo* info) {
  const VkResult result = g_trail->driver.vkBeginCommandBuffer(cmd, info);
  Buffer* const b = of(cmd);
  b->first = b->last = 0;
  b->graphics = b->compute = 0;
  if (b->slot < kSlots) {
    g_trail->seen[b->slot * 2] = 0;
    g_trail->seen[b->slot * 2 + 1] = 0;
  }
  return result;
}
VKAPI_ATTR void VKAPI_CALL bind(VkCommandBuffer cmd, VkPipelineBindPoint point, VkPipeline pipeline) {
  Buffer* const b = of(cmd);
  (point == VK_PIPELINE_BIND_POINT_COMPUTE ? b->compute : b->graphics) = uint64_t(pipeline);
  g_trail->driver.vkCmdBindPipeline(cmd, point, pipeline);
}
VKAPI_ATTR void VKAPI_CALL draw(VkCommandBuffer cmd, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
  step(cmd, What::kDraw, of(cmd)->graphics, a, b, [&] { g_trail->driver.vkCmdDraw(cmd, a, b, c, d); });
}
VKAPI_ATTR void VKAPI_CALL draw_indexed(VkCommandBuffer cmd, uint32_t a, uint32_t b, uint32_t c, int32_t d, uint32_t e) {
  step(cmd, What::kDraw, of(cmd)->graphics, a, b, [&] { g_trail->driver.vkCmdDrawIndexed(cmd, a, b, c, d, e); });
}
VKAPI_ATTR void VKAPI_CALL dispatch(VkCommandBuffer cmd, uint32_t x, uint32_t y, uint32_t z) {
  step(cmd, What::kDispatch, of(cmd)->compute, x, y, [&] { g_trail->driver.vkCmdDispatch(cmd, x, y, z); });
}
VKAPI_ATTR void VKAPI_CALL begin_pass(VkCommandBuffer cmd, const VkRenderPassBeginInfo* info, VkSubpassContents contents) {
  const VkExtent2D e = info->renderArea.extent;
  step(cmd, What::kPass, 0, e.width, e.height, [&] { g_trail->driver.vkCmdBeginRenderPass(cmd, info, contents); });
}
VKAPI_ATTR void VKAPI_CALL end_pass(VkCommandBuffer cmd) {
  step(cmd, What::kPassEnd, 0, 0, 0, [&] { g_trail->driver.vkCmdEndRenderPass(cmd); });
}
VKAPI_ATTR void VKAPI_CALL begin_rendering(VkCommandBuffer cmd, const VkRenderingInfo* info) {
  const VkExtent2D e = info->renderArea.extent;
  step(cmd, What::kPass, 0, e.width, e.height, [&] { g_trail->driver.vkCmdBeginRendering(cmd, info); });
}
VKAPI_ATTR void VKAPI_CALL end_rendering(VkCommandBuffer cmd) {
  step(cmd, What::kPassEnd, 0, 0, 0, [&] { g_trail->driver.vkCmdEndRendering(cmd); });
}
VKAPI_ATTR void VKAPI_CALL copy_buffer(VkCommandBuffer cmd, VkBuffer from, VkBuffer to, uint32_t n, const VkBufferCopy* r) {
  step(cmd, What::kCopy, uint64_t(to), uint32_t(r->size), n, [&] { g_trail->driver.vkCmdCopyBuffer(cmd, from, to, n, r); });
}
VKAPI_ATTR void VKAPI_CALL copy_in(VkCommandBuffer cmd, VkBuffer from, VkImage to, VkImageLayout l, uint32_t n,
                                   const VkBufferImageCopy* r) {
  step(cmd, What::kCopy, uint64_t(to), r->imageExtent.width, r->imageExtent.height,
       [&] { g_trail->driver.vkCmdCopyBufferToImage(cmd, from, to, l, n, r); });
}
VKAPI_ATTR void VKAPI_CALL copy_out(VkCommandBuffer cmd, VkImage from, VkImageLayout l, VkBuffer to, uint32_t n,
                                    const VkBufferImageCopy* r) {
  step(cmd, What::kCopy, uint64_t(from), r->imageExtent.width, r->imageExtent.height,
       [&] { g_trail->driver.vkCmdCopyImageToBuffer(cmd, from, l, to, n, r); });
}
VKAPI_ATTR void VKAPI_CALL copy_image(VkCommandBuffer cmd, VkImage from, VkImageLayout a, VkImage to, VkImageLayout b,
                                      uint32_t n, const VkImageCopy* r) {
  step(cmd, What::kCopy, uint64_t(to), r->extent.width, r->extent.height,
       [&] { g_trail->driver.vkCmdCopyImage(cmd, from, a, to, b, n, r); });
}
VKAPI_ATTR void VKAPI_CALL blit_image(VkCommandBuffer cmd, VkImage from, VkImageLayout a, VkImage to, VkImageLayout b,
                                      uint32_t n, const VkImageBlit* r, VkFilter f) {
  step(cmd, What::kCopy, uint64_t(to), uint32_t(r->dstOffsets[1].x), uint32_t(r->dstOffsets[1].y),
       [&] { g_trail->driver.vkCmdBlitImage(cmd, from, a, to, b, n, r, f); });
}
VKAPI_ATTR void VKAPI_CALL clear_color(VkCommandBuffer cmd, VkImage image, VkImageLayout l, const VkClearColorValue* v,
                                       uint32_t n, const VkImageSubresourceRange* r) {
  step(cmd, What::kClear, uint64_t(image), 0, 0, [&] { g_trail->driver.vkCmdClearColorImage(cmd, image, l, v, n, r); });
}
VKAPI_ATTR void VKAPI_CALL clear_depth(VkCommandBuffer cmd, VkImage image, VkImageLayout l,
                                       const VkClearDepthStencilValue* v, uint32_t n, const VkImageSubresourceRange* r) {
  step(cmd, What::kClear, uint64_t(image), 0, 0,
       [&] { g_trail->driver.vkCmdClearDepthStencilImage(cmd, image, l, v, n, r); });
}
VKAPI_ATTR VkResult VKAPI_CALL name(VkDevice device, const VkDebugUtilsObjectNameInfoEXT* info) {
  trail_named(info->objectType, info->objectHandle, info->pObjectName);
  const auto next = g_trail->driver.vkSetDebugUtilsObjectNameEXT;
  return next ? next(device, info) : VK_SUCCESS;
}

// Under g_objects_lock.
std::string called(uint64_t object) {
  if (!object) return "";
  const auto it = g_named.find(object);
  char text[40];
  std::snprintf(text, sizeof(text), "%llX", (unsigned long long)object);
  return it == g_named.end() ? text : "'" + it->second + "'";
}

void tell_buffer(const Buffer& b, uint32_t came, uint32_t done) {
  const Trail& t = *g_trail;
  const uint32_t from = done ? done : b.first;
  log(2, "the lost card: was in a command buffer of the steps %u to %u: done with %u, come to %u; from there on:", b.first,
      b.last, done, came);
  uint32_t lines = 0, same = 0;
  Step held;
  const auto say = [&] {
    if (!same) return;
    log(2, "the lost card:   step %u%s: %s %s, %u x %u%s", held.number, held.number <= done ? " (done)" : held.number > came ? " (not come to)" : "",
        what_name(held.what), called(held.object).c_str(), held.a, held.b,
        same > 1 ? (", " + std::to_string(same) + " such in a row").c_str() : "");
    ++lines;
  };
  for (uint32_t n = from; n <= b.last && n && lines < kLines; ++n) {
    const Step& s = t.steps[n % kSteps];
    if (s.number != n || s.slot != b.slot) continue;
    if (n > came) {  // the one that comes next, and no more
      say();
      held = s, same = 1;
      break;
    }
    if (same && s.what == held.what && s.object == held.object && held.number > done) {
      ++same;
      continue;
    }
    say();
    held = s, same = 1;
  }
  say();
}

}  // namespace

bool start_trail(Device& device, PFN_vkGetDeviceProcAddr get, bool uncached) {
  const auto mark = reinterpret_cast<PFN_vkCmdWriteBufferMarkerAMD>(get(device.handle, "vkCmdWriteBufferMarkerAMD"));
  if (!mark) return false;
  Trail* const t = new Trail;
  t->driver = device.fn;
  t->mark = mark;
  t->device = device.handle;
  VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  info.size = kSlots * 8;
  info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  if (device.fn.vkCreateBuffer(device.handle, &info, nullptr, &t->buffer) != VK_SUCCESS) return false;
  VkMemoryRequirements needs;
  device.fn.vkGetBufferMemoryRequirements(device.handle, t->buffer, &needs);
  VkMemoryAllocateInfo from{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  from.allocationSize = needs.size;
  constexpr VkMemoryPropertyFlags kWanted = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  constexpr VkMemoryPropertyFlags kUncached =
      VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD | VK_MEMORY_PROPERTY_DEVICE_UNCACHED_BIT_AMD;
  bool found = false;
  // First past the card's cache and in the PC, then either, then any.
  for (const int way : {3, 2, 1, 0})
    for (uint32_t i = 0; i < device.memory.memoryTypeCount && !found; ++i) {
      const VkMemoryPropertyFlags flags = device.memory.memoryTypes[i].propertyFlags;
      if (!(needs.memoryTypeBits >> i & 1) || (flags & kWanted) != kWanted || (!uncached && (flags & kUncached))) continue;
      if ((way & 2) && uncached && (flags & kUncached) != kUncached) continue;
      if ((way & 1) && (flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) continue;
      from.memoryTypeIndex = i;
      found = true;
    }
  void* mapped = nullptr;
  if (!found || device.fn.vkAllocateMemory(device.handle, &from, nullptr, &t->memory) != VK_SUCCESS ||
      device.fn.vkBindBufferMemory(device.handle, t->buffer, t->memory, 0) != VK_SUCCESS ||
      device.fn.vkMapMemory(device.handle, t->memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
    return false;  // what was made goes with the device
  }
  std::memset(mapped, 0, kSlots * 8);
  t->seen = static_cast<volatile uint32_t*>(mapped);
  g_trail = t;  // one of an earlier device stays: a thread may still look at it
  Functions& fn = device.fn;
  fn.vkSetDebugUtilsObjectNameEXT = name;
  fn.vkBeginCommandBuffer = begin;
  fn.vkCmdBindPipeline = bind;
  fn.vkCmdDraw = draw;
  fn.vkCmdDrawIndexed = draw_indexed;
  fn.vkCmdDispatch = dispatch;
  fn.vkCmdBeginRenderPass = begin_pass;
  fn.vkCmdEndRenderPass = end_pass;
  if (fn.vkCmdBeginRendering) fn.vkCmdBeginRendering = begin_rendering;
  if (fn.vkCmdEndRendering) fn.vkCmdEndRendering = end_rendering;
  fn.vkCmdCopyBuffer = copy_buffer;
  fn.vkCmdCopyBufferToImage = copy_in;
  fn.vkCmdCopyImageToBuffer = copy_out;
  fn.vkCmdCopyImage = copy_image;
  fn.vkCmdBlitImage = blit_image;
  fn.vkCmdClearColorImage = clear_color;
  fn.vkCmdClearDepthStencilImage = clear_depth;
  g_on = true;
  return true;
}

void end_trail(Device& device, bool stays) {
  Trail* const t = g_trail;
  if (!t || t->device != device.handle || !g_on.exchange(false) || stays) return;
  t->driver.vkDestroyBuffer(t->device, t->buffer, nullptr);
  t->driver.vkFreeMemory(t->device, t->memory, nullptr);
}

void trail_bound(const VkDebugUtilsMessengerCallbackDataEXT* data) {
  if (!data) return;
  const VkDeviceAddressBindingCallbackDataEXT* what = nullptr;
  for (const VkBaseInStructure* p = static_cast<const VkBaseInStructure*>(data->pNext); p; p = p->pNext)
    if (p->sType == VK_STRUCTURE_TYPE_DEVICE_ADDRESS_BINDING_CALLBACK_DATA_EXT)
      what = reinterpret_cast<const VkDeviceAddressBindingCallbackDataEXT*>(p);
  if (!what) return;
  Bound b;
  b.size = what->size;
  if (data->objectCount) b.type = data->pObjects[0].objectType, b.object = data->pObjects[0].objectHandle;
  const std::lock_guard<std::mutex> hold(g_objects_lock);
  if (what->bindingType == VK_DEVICE_ADDRESS_BINDING_TYPE_BIND_EXT) {
    g_bound[what->baseAddress] = b;
    return;
  }
  g_bound.erase(what->baseAddress);
  g_gone.emplace_back(what->baseAddress, b);
  if (g_gone.size() > kGone) g_gone.pop_front();
}

void trail_named(VkObjectType, uint64_t object, const char* text) {
  if (!text) return;
  const std::lock_guard<std::mutex> hold(g_objects_lock);
  g_named[object] = text;
}

void tell_trail() {
  if (!g_on.load()) return;
  Trail& t = *g_trail;
  const std::lock_guard<std::mutex> hold(t.buffers_lock);
  const std::lock_guard<std::mutex> objects(g_objects_lock);
  uint32_t open = 0, begun = 0;
  for (const auto& [cmd, b] : t.buffers) {
    if (b->slot >= kSlots || !b->last) continue;
    const uint32_t came = t.seen[b->slot * 2], done = t.seen[b->slot * 2 + 1];
    begun += came != 0;
    if (!came || done == b->last) continue;  // not begun, or through
    if (++open <= 6) tell_buffer(*b, came, done);
  }
  if (!open)
    log(2, "the lost card: all %u command buffers that it began are done (the last step made is %u): it was lost between two, "
           "or the driver refused a submit", begun, t.number.load());
}

void tell_address(uint64_t address, uint64_t precision) {
  const std::lock_guard<std::mutex> hold(g_objects_lock);
  if (g_bound.empty() && g_gone.empty()) return;
  const uint64_t low = precision > 1 ? address & ~(precision - 1) : address;
  const uint64_t high = precision > 1 ? low + precision : address + 1;
  uint32_t said = 0;
  const auto say = [&](const char* when, uint64_t base, const Bound& b) {
    log(2, "the lost card: %s at %llX, %llu bytes: object type %d %s", when, (unsigned long long)base,
        (unsigned long long)b.size, int(b.type), called(b.object).c_str());
    ++said;
  };
  for (const auto& [base, b] : g_bound)
    if (base < high && base + b.size > low && said < 6) say("there lies", base, b);
  for (auto it = g_gone.rbegin(); it != g_gone.rend() && said < 10; ++it)
    if (it->first < high && it->first + it->second.size > low) say("there lay, and is gone,", it->first, it->second);
  if (said) return;
  auto it = g_bound.upper_bound(address);
  if (it != g_bound.end()) say("nothing lies there; the next above", it->first, it->second);
  if (it != g_bound.begin()) --it, say("nothing lies there; the next below", it->first, it->second);
}

}  // namespace bf::render::backend
