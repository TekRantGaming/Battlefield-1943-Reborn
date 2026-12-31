// The recording of a draw (host_draw.h).
#include "host_draw.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <string_view>

#include "../../device/src/state.h"
#include "../../shaders/modification.h"
#include "fills.h"
#include "find_changes.h"
#include "host_resolve.h"
#include "texture_sets.h"
#include "vertex_ranges.h"

namespace bf::render::draw {

namespace {

constexpr uint32_t kColorDepth = 4, kDepthOnly = 5;  // RB_MODECONTROL edram_mode

float as_float(uint32_t bits) {
  float f;
  std::memcpy(&f, &bits, 4);
  return f;
}

const uint32_t (&fetch_words(const bf::device::State& state))[32][6] {
  static_assert(sizeof(state.sent.fetch) == sizeof(uint32_t[32][6]));
  return *reinterpret_cast<const uint32_t(*)[32][6]>(state.sent.fetch.data());
}

bool drawn(DrawResult result) { return result == DrawResult::kDrawn || result == DrawResult::kUploads; }

bool same(const VkRect2D& a, const VkRect2D& b) {
  return a.offset.x == b.offset.x && a.offset.y == b.offset.y && a.extent.width == b.extent.width &&
         a.extent.height == b.extent.height;
}

// The moves of a draw's targets together: another number as soon as one of them has another image.
uint64_t moves_of(const Target* const (&targets)[5]) {
  uint64_t moves = 0;
  for (const Target* t : targets) moves += t ? t->moves : 0;
  return moves;
}

bool same(const VkViewport& a, const VkViewport& b) { return !std::memcmp(&a, &b, sizeof(a)); }

// The draw's state in a pass with the targets of these formats.
FixedState wide_state(const FixedState& drawn, const VkFormat (&formats)[5]) {
  uint32_t colors = 4;
  while (colors && formats[colors - 1] == VK_FORMAT_UNDEFINED) --colors;
  return draw::wide_state(drawn, colors, formats[4] != VK_FORMAT_UNDEFINED);
}

// NativeXRenderer's on_target: never left of or above the target.
VkRect2D on_target(const VkRect2D& r) {
  const int64_t left = std::max<int64_t>(r.offset.x, 0), top = std::max<int64_t>(r.offset.y, 0);
  const int64_t right = std::max<int64_t>(int64_t(r.offset.x) + r.extent.width, left);
  const int64_t bottom = std::max<int64_t>(int64_t(r.offset.y) + r.extent.height, top);
  return {{int32_t(left), int32_t(top)}, {uint32_t(right - left), uint32_t(bottom - top)}};
}

// A viewport Vulkan takes: inside the bounds every device has, with a size.
bool drawable(const VkViewport& v) {
  const float right = v.x + v.width, bottom = v.y + v.height;
  return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(right) && std::isfinite(bottom) && v.width > 0.0f &&
         v.height != 0.0f && std::fabs(v.x) <= 32768.0f && std::fabs(v.y) <= 32768.0f && right <= 32767.0f &&
         std::fabs(bottom) <= 32768.0f;
}

// The lines of 64 bytes of the state's fields that hold a member of them (DrawChanges::lines).
constexpr uint32_t lines_of(size_t offset, size_t bytes) {
  uint32_t lines = 0;
  for (size_t line = offset / 64; line <= (offset + bytes - 1) / 64; ++line) lines |= 1u << line;
  return lines;
}
#define BF_LINES_OF(member) \
  lines_of(offsetof(bf::device::Fields, member), sizeof(static_cast<bf::device::Fields*>(nullptr)->member))
// The registers that decide a recipe (fixed_registers, and the primitives' hos_control). The last four lie among states
// that change from draw to draw, so they are compared one by one.
constexpr uint32_t kRegisterLines =
    BF_LINES_OF(targets.surface_info) | BF_LINES_OF(targets.info) | BF_LINES_OF(targets.color_mask) |
    BF_LINES_OF(blend.target0) | BF_LINES_OF(blend.target) | BF_LINES_OF(blend.color_control) |
    BF_LINES_OF(depth.control) | BF_LINES_OF(depth.reference_back) | BF_LINES_OF(depth.reference) |
    BF_LINES_OF(raster.control) | BF_LINES_OF(raster.clip_control) | BF_LINES_OF(raster.transform_control) |
    BF_LINES_OF(raster.vertex_control) | BF_LINES_OF(raster.depth_offset) | BF_LINES_OF(view.transform) |
    BF_LINES_OF(view.window_scissor) | BF_LINES_OF(view.screen_scissor);
constexpr uint32_t kFewRegisterLines = BF_LINES_OF(view.window_offset) | BF_LINES_OF(tessellation.control) |
                                       BF_LINES_OF(tessellation.output_path) | BF_LINES_OF(programs.mode);

// Those of the system constants that no recipe holds.
constexpr uint32_t kSystemLines = BF_LINES_OF(blend.alpha_reference) | BF_LINES_OF(geometry.restart_index) |
                                  BF_LINES_OF(geometry.maximum_index) | BF_LINES_OF(geometry.minimum_index) |
                                  BF_LINES_OF(tessellation.maximum) | BF_LINES_OF(tessellation.minimum) |
                                  BF_LINES_OF(raster.point_size) | BF_LINES_OF(raster.point_limits);

// The groups of four float vectors a shader reads, the first in the top bit, as DrawChanges has them.
uint64_t float_groups(const bf_shaders::ShaderAnalysis& analysis) {
  uint64_t groups = 0;
  for (uint32_t g = 0; g < 64; ++g) {
    if ((analysis.float_bitmap[g / 16] >> (4 * (g % 16))) & 0xF) groups |= uint64_t(1) << (63 - g);
  }
  return groups;
}

// How many vectors pack_float_constants gives for it.
uint32_t packed_floats(const bf_shaders::ShaderAnalysis& analysis) {
  uint32_t count = 0;
  for (uint64_t bits : analysis.float_bitmap) count += uint32_t(std::popcount(bits));
  return count;
}

// The fetch constants whose vertices a shader reads: three vertex fetch constants lie in one of the 32.
uint32_t vertex_constants(const bf_shaders::ShaderAnalysis& analysis) {
  uint32_t constants = 0;
  for (uint32_t block = 0; block < 3; ++block) {
    for (uint32_t left = analysis.vertex_fetch_bitmap[block]; left; left &= left - 1) {
      constants |= 1u << ((32 * block + uint32_t(std::countr_zero(left))) / 3);
    }
  }
  return constants;
}

// The words of a call's surfaces that decide its targets: not the objects, which only say that one is bound.
void surface_words(const GuestSurface (&surfaces)[5], uint32_t (&words)[25]) {
  uint32_t* w = words;
  for (const GuestSurface& s : surfaces) {
    const bool bound = bool(s);
    *w++ = bound ? 1u + s.depth : 0u;
    *w++ = bound ? s.surface_info : 0;
    *w++ = bound ? s.info : 0;
    *w++ = bound ? s.width : 0;
    *w++ = bound ? s.height : 0;
  }
}

// Whether a draw of the shader that fills targets (fills.h) into one color target alone writes each component of each
// pixel that it meets.
bool may_fill(const FixedRegisters& regs, const FixedState& state, const bf_shaders::ShaderAnalysis& vertex,
              const bf_shaders::ShaderAnalysis* pixel) {
  const BlendTarget& t = state.targets[0];
  if (state.color_targets != 1 || state.depth_target || t.enable || t.write_mask != 0xF || !pixel) return false;
  const uint32_t control = regs.color_control;  // the alpha test and alpha to mask leave points out
  if (((control & 8) && (control & 7) != 7) || (control & 16)) return false;
  if (pixel->kills_pixels || pixel->writes_depth || pixel->memexport_eM_written) return false;
  return state.cull_mode == VK_CULL_MODE_NONE && state.polygon_mode == VK_POLYGON_MODE_FILL &&
         vertex.float_count == kFillFloats && !vertex.float_dynamic_addressing;
}

// Whether a shader's textures are all of one fetch constant (terrain_height_binding asks for that first).
bool one_texture(const std::vector<TextureBinding>& bindings) {
  for (const TextureBinding& b : bindings) {
    if (b.fetch_constant != bindings.front().fetch_constant) return false;
  }
  return !bindings.empty();
}

// How a draw has its depth surface bound, for the shadow maps' rule (Targets::kind_for).
Binding depth_binding(const DrawCall& call) {
  const bool color = call.surfaces[0] || call.surfaces[1] || call.surfaces[2] || call.surfaces[3];
  return color ? Binding::kWithColor : Binding::kDepthOnly;
}

// D263 (0.4.8.7): the ground's opaque draws overlap their depth partitions. The depth range and the NDC z of the system
// constants both take it, as NativeXRenderer's viewport and FillSystemConstants do.
void widen_partition(Viewport& v, float k) {
  float z[4] = {v.z_min, v.z_max, v.ndc_scale[2], v.ndc_offset[2]};
  partition_overlap(z, true, k);
  v.z_min = z[0], v.z_max = z[1], v.ndc_scale[2] = z[2], v.ndc_offset[2] = z[3];
}

// The viewport and the scissor on the host, at the scale of the targets.
void host_area(const Viewport& vp, const Scissor& sc, const RenderScale& scale, VkViewport& v, VkRect2D& rect) {
  const float height = float(vp.xy_extent[1]) * scale.y;
  v.x = float(vp.xy_offset[0]) * scale.x;
  v.width = float(vp.xy_extent[0]) * scale.x;
  // DiligentCore's CommitViewports turns the viewport upside down to be consistent with Direct3D.
  v.y = float(vp.xy_offset[1]) * scale.y + height;
  v.height = -height;
  v.minDepth = vp.z_min;
  v.maxDepth = vp.z_max;
  int32_t left = scale.host_x(sc.offset[0]), top = scale.host_y(sc.offset[1]);
  int32_t right = scale.host_x(int64_t(sc.offset[0]) + sc.extent[0]);
  int32_t bottom = scale.host_y(int64_t(sc.offset[1]) + sc.extent[1]);
  // NativeXRenderer's on_target: never left of or above the target.
  left = std::max(left, 0), top = std::max(top, 0);
  right = std::max(right, left), bottom = std::max(bottom, top);
  rect = {{left, top}, {uint32_t(right - left), uint32_t(bottom - top)}};
}

template <typename T>
bool alike(const T& a, const T& b) {
  return !std::memcmp(&a, &b, sizeof(T));
}

// Whether a DrawOver says all it needs.
bool complete(const DrawOver& o) {
  const bool color = !o.depth_only, depth = !o.color_only;
  if (!color && !depth) return false;
  if (color && (!o.color || o.color_format == VK_FORMAT_UNDEFINED)) return false;
  if (depth && (!o.depth || o.depth_format == VK_FORMAT_UNDEFINED)) return false;
  if (!o.width || !o.height || o.push_size > DrawOver::kPushBytes || (o.push_size && !o.push)) return false;
  if (o.own_pixel) return true;
  return o.fragment ? o.set_layout && o.set : o.depth_only;
}

// The state of a draw drawn again: over_state's, changed as the DrawOver says.
FixedState state_over(const FixedState& drawn_state, const DrawOver& o, bool pixel) {
  constexpr uint8_t kKeep = DrawOver::kKeep;
  FixedState s = over_state(drawn_state, o.write_mask);
  if (o.color_only) {
    s.depth_target = 0;
    s.depth_test = 0;
  } else {
    if (o.depth_compare != kKeep) {
      s.depth_compare = o.depth_compare;
    } else {
      s.depth_compare = drawn_state.depth_test ? drawn_state.depth_compare : uint8_t(VK_COMPARE_OP_ALWAYS);
    }
    s.depth_write = o.depth_write == kKeep ? uint8_t(drawn_state.depth_test && drawn_state.depth_write) : o.depth_write;
    // The draw's own test stays off when it was off (NativeXRenderer's KeepSkinDraw), unless something else is asked
    // for: a depth is written or compared only with the test on.
    if (s.depth_write || (o.depth_compare != kKeep && o.depth_compare != uint8_t(VK_COMPARE_OP_EQUAL))) s.depth_test = 1;
  }
  if (o.depth_only) {
    s.color_targets = 0;
    std::memset(&s.targets[0], 0, sizeof(s.targets[0]));
  } else {
    if (o.keep_blend) {
      if (drawn_state.color_targets) s.targets[0] = drawn_state.targets[0];
    } else if (o.blend) {
      s.targets[0] = *o.blend;
    }
    s.targets[0].write_mask = pixel ? uint8_t(o.write_mask & 0xF) : uint8_t(0);  // with no pixel shader, no color
  }
  if (o.cull != kKeep) s.cull_mode = o.cull;
  if (o.mirrored) {
    s.front_face = s.front_face == uint8_t(VK_FRONT_FACE_CLOCKWISE) ? uint8_t(VK_FRONT_FACE_COUNTER_CLOCKWISE)
                                                                    : uint8_t(VK_FRONT_FACE_CLOCKWISE);
  }
  if (o.change_bias) {
    s.depth_bias_constant = o.bias_constant;
    s.depth_bias_slope = o.bias_slope;
  }
  return s;
}

}  // namespace

bool DrawConstants::used(uint32_t reg) const {
  return analysis && reg < 256 && ((analysis->float_bitmap[reg >> 6] >> (reg & 63)) & 1);
}

float* DrawConstants::at(uint32_t reg) const {
  if (!values || !used(reg)) return nullptr;
  uint32_t index = 0;
  for (uint32_t i = 0; i < reg >> 6; ++i) index += uint32_t(std::popcount(uint64_t(analysis->float_bitmap[i])));
  const uint64_t below = (uint64_t(1) << (reg & 63)) - 1;
  index += uint32_t(std::popcount(uint64_t(analysis->float_bitmap[reg >> 6]) & below));
  return index < count ? values + 4 * size_t(index) : nullptr;
}

const char* draw_result_name(DrawResult result) {
  static const char* const kNames[] = {
      "drawn",         "EDRAM mode",     "no vertex shader", "no pixel shader", "memory export",
      "no rasterization", "primitives",   "no vertices",      "topology",        "no translation",
      "shader module", "no targets",     "pipeline",         "compiling",       "empty viewport",
      "empty scissor", "invalid fetch",  "constants full",   "texture objects", "texture set",
      "indices",       "uploads",        "vertex resolve first", "left out",
  };
  static_assert(sizeof(kNames) / sizeof(kNames[0]) == uint32_t(DrawResult::kCount));
  return uint32_t(result) < uint32_t(DrawResult::kCount) ? kNames[uint32_t(result)] : "?";
}

HostDraws::HostDraws() = default;
HostDraws::~HostDraws() { destroy(); }

void HostDraws::set_check_changes(bool on) {
  finder_ = on ? std::make_unique<ChangeFinder>() : nullptr;
  checked_ = system_;
}

void HostDraws::take_changes(const DrawCall& call) {
  if (finder_) check_changes(call);
  const DrawChanges* const c = call.changes;
  if (!c) {
    forget_kept();
    return;
  }
  const uint32_t fetch = __builtin_bitreverse32(c->fetch);
  textures_.words_changed(fetch);
  sent_.sampled &= ~fetch;
  sent_.fetched &= ~fetch;
  stale_.fetch |= fetch;
  stale_.lines |= c->lines;
  stale_.programs |= c->programs;
  stale_.surfaces |= c->surfaces;
  stale_.system_lines |= c->lines;
  stale_.floats[0] |= c->vertex;
  stale_.floats[1] |= c->pixel;
  stale_.bool_loop |= c->bool_loop;
}

void HostDraws::check_changes(const DrawCall& call) {
  const bool first = !finder_->known();
  const DrawChanges now = finder_->find(call);
  const DrawChanges* const said = call.changes;
  if (!said || first) return;
  const auto broken = [&](const char* part, uint32_t index) {
    if (++broken_changes_ > 20) return;
    backend::log(1, "a draw (shaders %016llX %016llX) did not say that its %s %u changed",
                 (unsigned long long)call.vertex_hash, (unsigned long long)call.pixel_hash, part, index);
  };
  for (uint32_t left = now.lines & ~said->lines; left; left &= left - 1) {
    broken("line of the fields", uint32_t(std::countr_zero(left)));
  }
  for (uint32_t s = 0; s < 2; ++s) {
    for (uint64_t left = s ? now.pixel & ~said->pixel : now.vertex & ~said->vertex; left; left &= left - 1) {
      broken(s ? "group of pixel constants" : "group of vertex constants", 63 - uint32_t(std::countr_zero(left)));
    }
  }
  for (uint32_t left = now.fetch & ~said->fetch; left; left &= left - 1) {
    broken("fetch constant", 31 - uint32_t(std::countr_zero(left)));
  }
  if (now.bool_loop && !said->bool_loop) broken("bool and loop constants", 0);
  if (now.clip_planes && !said->clip_planes) broken("clip planes", 0);
  if (now.programs && !said->programs) broken("programs", 0);
  if (now.surfaces && !said->surfaces) broken("surfaces", 0);
}

bool HostDraws::create(const DrawResources& resources, const DrawOptions& options, std::string* error) {
  destroy();
  r_ = resources;
  options_ = options;
  TextureFacts* const facts = r_.matched && r_.matched->on() ? &r_.matched->facts() : nullptr;
  textures_.create({r_.textures, r_.bindings, r_.views, r_.resolved, r_.samplers, r_.sets, r_.dirty, facts});
  stale_ = Stale();
  sent_ = Sent();
  ranges_of_ = RangesOf();
  own_uploaded_ = 0;
  soft_shadows_ = SoftShadows();
  const auto& fn = r_.device->fn;
  // N07: the guest memory binding is an array of Geometry::memory_parts storage buffers (the pipelines' set 0 layout
  // is made with as many).
  const uint32_t parts = r_.geometry->memory_parts();
  VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, parts};
  VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool.maxSets = 2;
  pool.poolSizeCount = 1;
  pool.pPoolSizes = &size;
  if (fn.vkCreateDescriptorPool(r_.device->handle, &pool, nullptr, &pool_) != VK_SUCCESS) {
    if (error) *error = "vkCreateDescriptorPool for the guest memory set";
    return false;
  }
  const VkDescriptorSetLayout layouts[2] = {r_.pipelines->shared_memory_layout(), r_.pipelines->empty_layout()};
  VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  allocate.descriptorPool = pool_;
  allocate.descriptorSetCount = 2;
  allocate.pSetLayouts = layouts;
  VkDescriptorSet made[2] = {};
  if (fn.vkAllocateDescriptorSets(r_.device->handle, &allocate, made) != VK_SUCCESS) {
    if (error) *error = "vkAllocateDescriptorSets for the guest memory set";
    destroy();
    return false;
  }
  shared_memory_ = made[0];
  empty_ = made[1];
  VkDescriptorBufferInfo buffers[4];
  for (uint32_t i = 0; i < parts; ++i) buffers[i] = r_.geometry->guest_descriptor(i);
  VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
  write.dstSet = shared_memory_;
  write.dstBinding = 0;
  write.descriptorCount = parts;
  write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  write.pBufferInfo = buffers;
  fn.vkUpdateDescriptorSets(r_.device->handle, 1, &write, 0, nullptr);
  for (std::vector<uint32_t>& floats : floats_) floats.assign(256 * 4, 0);
  packed_[0] = packed_[1] = false;
  last_registers_[0] = last_registers_[1] = nullptr;
  std::memset(&system_, 0, sizeof(system_));
  checked_ = system_;
  return true;
}

void HostDraws::destroy() {
  drop_recipes();
  if (r_.device) {
    const auto& fn = r_.device->fn;
    const VkDevice d = r_.device->handle;
    for (auto& [key, framebuffer] : over_framebuffers_) fn.vkDestroyFramebuffer(d, framebuffer, nullptr);
    for (auto& [key, pass] : over_passes_) fn.vkDestroyRenderPass(d, pass, nullptr);
  }
  over_framebuffers_.clear();
  over_passes_.clear();
  if (pool_ && r_.device) r_.device->fn.vkDestroyDescriptorPool(r_.device->handle, pool_, nullptr);
  pool_ = VK_NULL_HANDLE;
  shared_memory_ = empty_ = VK_NULL_HANDLE;
  open_ = Open();
}

void HostDraws::end_pass(VkCommandBuffer cmd) {
  bound_ = Bound();
  broken_ = VK_NULL_HANDLE;
  if (!open_.pass) return;
  r_.device->fn.vkCmdEndRenderPass(cmd);
  open_ = Open();
}

void HostDraws::break_pass(VkCommandBuffer cmd) {
  last_.outside = true;
  if (!open_.pass) return;
  ++stats_.pass_breaks;
  const VkFramebuffer was = open_.framebuffer;
  end_pass(cmd);
  broken_ = was;
}

void HostDraws::after_break(VkCommandBuffer cmd, const DrawOver& over) {
  VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  VkPipelineStageFlags stages = 0;
  if (!over.depth_only) {
    stages |= VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    b.srcAccessMask |= VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    b.dstAccessMask |= VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  }
  if (!over.color_only) {
    stages |= VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    b.srcAccessMask |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    b.dstAccessMask |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
  }
  r_.device->fn.vkCmdPipelineBarrier(cmd, stages, stages, 0, 1, &b, 0, nullptr, 0, nullptr);
}

void HostDraws::add_hook(DrawHook* hook) {
  if (!hook) return;
  for (const Hook& h : hooks_) {
    if (h.hook == hook) return;
  }
  hooks_.push_back({hook, 0, false});
  hooks_changed();
}

void HostDraws::remove_hook(DrawHook* hook) {
  hooks_.erase(std::remove_if(hooks_.begin(), hooks_.end(), [&](const Hook& h) { return h.hook == hook; }),
               hooks_.end());
  hooks_changed();
}

void HostDraws::hooks_changed() {
  hook_calls_ = 0;
  for (Hook& h : hooks_) {
    h.calls = h.hook->calls();
    hook_calls_ |= h.calls;
  }
}

DrawResult HostDraws::told(VkCommandBuffer cmd, const DrawHookInfo& info, DrawResult result) {
  if (!last_.hooked) return result;
  for (const Hook& h : hooks_) {
    if (h.calls & kHookAfter) h.hook->after(cmd, info, result);
  }
  return result;
}

std::vector<uint32_t> HostDraws::words(const Pipelines::Shader& shader) const {
  const Pipelines::Words words = shader.variant ? nullptr : r_.pipelines->words(shader);
  return words ? std::vector<uint32_t>(words->data(), words->data() + words->size()) : std::vector<uint32_t>();
}

void HostDraws::begin_last() {
  last_.used_textures = 0;
  last_.vertex_floats = last_.pixel_floats = 0;
  last_.refusal = Refusal::kNone;
  last_.pipeline_refusal = Pipelines::Refusal::kNone;
  last_.index_problem = IndexProblem::kNone;
  last_.new_pass = last_.outside = false;
  last_.first_vertex.clear();
  last_.hooked = last_.classified = false;
  last_.classes = 0;
  last_.scissor_changed = false;
  last_.views_replaced = 0;
  last_.pipeline_kept = false;
  last_.over = false;
  last_.system = nullptr;
  last_.chosen = last_.viewport_changed = false;
  recorded_.drawn = false;
  recorded_.textures[0] = recorded_.textures[1] = {};
  recorded_.sampled_count = 0;
}

void HostDraws::forget_last() {
  std::vector<ResolvedTexture*> first = std::move(last_.first_vertex);
  last_ = Last();
  last_.first_vertex = std::move(first);
  last_of_ = nullptr;
  begin_last();
}

void HostDraws::take_recipe(const Recipe& r) {
  last_.vertex_key = r.vertex_key;
  last_.pixel_key = r.pixel_key;
  last_.pixel_shader = r.pixel_analysis != nullptr;
  last_.fixed = r.fixed;
  last_.viewport = r.viewport;
  last_.scissor = r.scissor;
  last_.host_viewport = r.host_viewport;
  if (r.jitters) last_.host_viewport.x += jitter_[0], last_.host_viewport.y += jitter_[1];
  last_.host_scissor = r.host_scissor;
  last_.samples = r.samples;
  last_.terrain_overlap = r.overlaps;
  last_.nan_clip = r.nan_clip;
  last_.vertex_analysis = r.vertex_analysis;
  last_.pixel_analysis = r.pixel_analysis;
  last_.vertex = r.vertex;
  last_.pixel = r.pixel;
  recorded_.topology = r.topology;
  if (r.sized) {
    recorded_.scale = r.sized->scale;
    recorded_.guest_width = r.sized->guest_width;
    recorded_.guest_height = r.sized->guest_height;
  }
  last_of_ = &r;
}

void HostDraws::submitted(uint64_t point) {
  r_.constants->close(point);
  r_.sets->close(point);
  r_.geometry->submitted(point);
  if (r_.uploads) r_.uploads->submitted();
  ranges_of_.uploaded_at = ~uint64_t(0);  // the ranges of the draw before are in use anew
  own_uploaded_ = 0;
  r_.textures->submitted(point);
}

bool HostDraws::OverFramebufferKey::operator<(const OverFramebufferKey& o) const {
  if (pass != o.pass) return pass < o.pass;
  if (color != o.color) return color < o.color;
  if (depth != o.depth) return depth < o.depth;
  return width != o.width ? width < o.width : height < o.height;
}

bool HostDraws::over_pass(const DrawOver& over, VkRenderPass& pass, VkFramebuffer& framebuffer) {
  const auto& fn = r_.device->fn;
  const VkDevice d = r_.device->handle;
  const bool with_color = !over.depth_only, with_depth = !over.color_only;
  const OverPassKey pk{with_color ? over.color_format : VK_FORMAT_UNDEFINED,
                       with_depth ? over.depth_format : VK_FORMAT_UNDEFINED, over.samples};
  const VkSampleCountFlagBits samples = over.samples == 4   ? VK_SAMPLE_COUNT_4_BIT
                                        : over.samples == 2 ? VK_SAMPLE_COUNT_2_BIT
                                                            : VK_SAMPLE_COUNT_1_BIT;
  auto p = over_passes_.find(pk);
  if (p != over_passes_.end()) {
    pass = p->second;
  } else {
    // As Targets::pass makes the draws' passes: loaded and stored, left in the attachment layouts. The depth is
    // stored too, so a pass that does not write it keeps it (its stencil as well).
    VkAttachmentDescription attachments[2]{};
    uint32_t count = 0;
    VkAttachmentReference color{}, depth{};
    if (with_color) {
      VkAttachmentDescription& a = attachments[count];
      a.format = over.color_format;
      a.samples = samples;
      a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
      a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
      a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
      a.initialLayout = a.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      color = {count++, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    }
    if (with_depth) {
      VkAttachmentDescription& a = attachments[count];
      a.format = over.depth_format;
      a.samples = samples;
      a.loadOp = a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
      a.storeOp = a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
      a.initialLayout = a.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
      depth = {count++, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    }
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = with_color ? 1 : 0;
    subpass.pColorAttachments = with_color ? &color : nullptr;
    subpass.pDepthStencilAttachment = with_depth ? &depth : nullptr;
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = count;
    info.pAttachments = attachments;
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    if (fn.vkCreateRenderPass(d, &info, nullptr, &pass) != VK_SUCCESS) return false;
    over_passes_.emplace(pk, pass);
  }
  const OverFramebufferKey fk{pass, with_color ? over.color : VK_NULL_HANDLE, with_depth ? over.depth : VK_NULL_HANDLE,
                              over.width, over.height};
  auto f = over_framebuffers_.find(fk);
  if (f != over_framebuffers_.end()) {
    framebuffer = f->second;
    return true;
  }
  VkImageView views[2];
  uint32_t count = 0;
  if (with_color) views[count++] = over.color;
  if (with_depth) views[count++] = over.depth;
  VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
  info.renderPass = pass;
  info.attachmentCount = count;
  info.pAttachments = views;
  info.width = over.width;
  info.height = over.height;
  info.layers = 1;
  if (fn.vkCreateFramebuffer(d, &info, nullptr, &framebuffer) != VK_SUCCESS) return false;
  over_framebuffers_.emplace(fk, framebuffer);
  return true;
}

void HostDraws::drop_over(VkImageView view) {
  if (!r_.device || !view) return;
  for (auto it = over_framebuffers_.begin(); it != over_framebuffers_.end();) {
    if (it->first.color == view || it->first.depth == view) {
      r_.device->fn.vkDestroyFramebuffer(r_.device->handle, it->second, nullptr);
      it = over_framebuffers_.erase(it);
    } else {
      ++it;
    }
  }
}

bool HostDraws::begin_pass(VkCommandBuffer cmd, VkRenderPass pass, VkFramebuffer framebuffer, uint32_t width,
                           uint32_t height, const Targets::PassClears* clears) {
  if (open_.pass == pass && open_.framebuffer == framebuffer) return false;
  end_pass(cmd);
  VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  begin.renderPass = clears ? clears->pass : pass;
  begin.framebuffer = framebuffer;
  begin.renderArea = {{0, 0}, {width, height}};
  if (clears) begin.clearValueCount = clears->count, begin.pClearValues = clears->values;
  r_.device->fn.vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
  open_.pass = pass;
  open_.framebuffer = framebuffer;
  last_.new_pass = true;
  ++stats_.passes;
  return true;
}

void HostDraws::bind(VkCommandBuffer cmd, const Binds& b) {
  const auto& fn = r_.device->fn;
  const Pipelines::Layout& layout = *b.pipeline->layout;
  if (bound_.cmd != cmd) {
    bound_ = Bound();
    bound_.cmd = cmd;
  }
  const VkPipeline drawn_with = b.twin ? b.twin : b.pipeline->pipeline;
  if (bound_.pipeline != drawn_with) {
    fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, drawn_with);
    bound_.pipeline = drawn_with;
  } else {
    last_.pipeline_kept = true;
    ++stats_.pipelines_kept;
  }
  // A layout with other push constants is compatible with none of the sets bound before.
  if (bound_.push != layout.push) {
    bound_.memory = bound_.constants = false;
    bound_.sets[0] = bound_.sets[1] = VK_NULL_HANDLE;
    bound_.push = layout.push;
  }
  // What each set is, and whether it has to be bound.
  struct Part {
    VkDescriptorSet set = VK_NULL_HANDLE;
    bool send = false;
    const uint32_t* offsets = nullptr;
    uint32_t offset_count = 0;
  } parts[kSetCount];
  parts[kSetSharedMemory] = {shared_memory_, !bound_.memory};
  bound_.memory = true;
  parts[kSetConstants] = {b.constants->set,
                          !bound_.constants ||
                              std::memcmp(bound_.offsets, b.constants->offsets, sizeof(bound_.offsets)) != 0,
                          b.constants->offsets, kConstantsBindings};
  if (parts[kSetConstants].send) {
    std::memcpy(bound_.offsets, b.constants->offsets, sizeof(bound_.offsets));
    bound_.constants = true;
  }
  // The set layouts of 0 and 1 are the same in every layout. The pixel textures' set stays only when the layout of
  // the vertex textures' is the same too.
  bool lower_same = true;
  for (uint32_t s = 0; s < 2; ++s) {
    const VkDescriptorSetLayout set_layout = layout.sets[kSetTexturesVertex + s];
    const bool layout_same = lower_same && bound_.layouts[s] == set_layout;
    if (!layout_same) bound_.sets[s] = VK_NULL_HANDLE;
    bound_.layouts[s] = set_layout;
    lower_same = layout_same;
    Part& part = parts[kSetTexturesVertex + s];
    part.set = b.sets[s];
    if (!b.sets[s]) {
      if (set_layout == r_.pipelines->empty_layout()) part.set = empty_;  // never sent for itself
      continue;
    }
    const bool dynamic = s == 1 && b.offset_count;
    if (bound_.sets[s] == b.sets[s] && !dynamic) continue;
    part.send = true;
    if (dynamic) {
      part.offsets = b.offsets;
      part.offset_count = b.offset_count;
    }
    bound_.sets[s] = dynamic ? VK_NULL_HANDLE : b.sets[s];
  }
  // Neighbours go in one call, and a set between two that go takes part when it is known: a call of the driver costs
  // more than a set does. Nearly every draw changes the constants, and many the pixel textures with them.
  for (uint32_t first = 0; first < kSetCount;) {
    if (!parts[first].send) {
      ++first;
      continue;
    }
    constexpr uint32_t kMoreOffsets = 8;  // of a feature's set (DrawOver::set_offsets); one with more goes by itself
    const auto joins = [&](uint32_t s) {
      return s < kSetCount && parts[s].send && parts[s].offset_count <= kMoreOffsets;
    };
    uint32_t end = first + 1;
    while (joins(end) || (joins(end + 1) && parts[end].set && !parts[end].offsets)) ++end;
    VkDescriptorSet sets[kSetCount];
    uint32_t offsets[kConstantsBindings + kMoreOffsets], count = 0;
    const uint32_t* given = nullptr;  // where the offsets of all of them stand
    for (uint32_t s = first; s < end; ++s) {
      sets[s - first] = parts[s].set;
      if (!parts[s].offset_count) continue;
      if (!count) {
        given = parts[s].offsets;
      } else {
        if (given != offsets) std::memcpy(offsets, given, 4 * count);
        std::memcpy(offsets + count, parts[s].offsets, 4 * parts[s].offset_count);
        given = offsets;
      }
      count += parts[s].offset_count;
    }
    fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout.layout, first, end - first, sets, count,
                               given);
    first = end;
  }
  if (!bound_.factors || std::memcmp(bound_.blend, b.blend, sizeof(bound_.blend))) {
    fn.vkCmdSetBlendConstants(cmd, b.blend);
    std::memcpy(bound_.blend, b.blend, sizeof(bound_.blend));
  }
  // NativeXRenderer sets the reference only with stencil on; the pipeline's state is dynamic either way, so it is
  // given at every draw (0 without stencil, a value no test reads).
  if (!bound_.factors || bound_.stencil_reference != b.stencil_reference) {
    fn.vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, b.stencil_reference);
    bound_.stencil_reference = b.stencil_reference;
  }
  bound_.factors = true;
  if (b.pipeline->depth_bias &&
      (!bound_.bias || bound_.bias_constant != b.state->depth_bias_constant ||
       std::memcmp(&bound_.bias_slope, &b.state->depth_bias_slope, sizeof(bound_.bias_slope)))) {
    fn.vkCmdSetDepthBias(cmd, float(b.state->depth_bias_constant), 0.0f, b.state->depth_bias_slope);
    bound_.bias = true;
    bound_.bias_constant = b.state->depth_bias_constant;
    bound_.bias_slope = b.state->depth_bias_slope;
  }
  if (b.index->indexed && (!bound_.index || bound_.index_buffer != b.index->buffer ||
                           bound_.index_offset != b.index->offset || bound_.index_type != b.index->type)) {
    r_.geometry->bind(cmd, *b.index);
    bound_.index = true;
    bound_.index_buffer = b.index->buffer;
    bound_.index_offset = b.index->offset;
    bound_.index_type = b.index->type;
  }
}

void HostDraws::set_area(VkCommandBuffer cmd, const VkViewport& viewport, const VkRect2D& scissor) {
  const auto& fn = r_.device->fn;
  if (!bound_.area || !same(bound_.viewport, viewport)) {
    fn.vkCmdSetViewport(cmd, 0, 1, &viewport);
    bound_.viewport = viewport;
  }
  if (!bound_.area || !same(bound_.scissor, scissor)) {
    fn.vkCmdSetScissor(cmd, 0, 1, &scissor);
    bound_.scissor = scissor;
  }
  bound_.area = true;
}

void HostDraws::issue(VkCommandBuffer cmd, const IndexBinding& index) {
  if (index.indexed) {
    r_.device->fn.vkCmdDrawIndexed(cmd, index.count, 1, 0, 0, 0);
  } else {
    r_.device->fn.vkCmdDraw(cmd, index.count, 1, 0, 0);
  }
}

DrawResult HostDraws::draw(VkCommandBuffer cmd, const DrawCall& call) {
  take_changes(call);
  return record(cmd, call, nullptr);
}

DrawResult HostDraws::draw_over(VkCommandBuffer cmd, const DrawCall& call, const DrawOver& over) {
  ++stats_.overs;
  forget_kept();
  const DrawResult result = record(cmd, call, &over);
  forget_kept();
  if (!over.keep_open) end_pass(cmd);
  if (drawn(result)) ++stats_.overs_drawn;
  return result;
}

bool HostDraws::recorded(RecordedDraw& out) const {
  if (!recorded_.drawn) return false;
  fill_recorded(out);
  return true;
}

void HostDraws::fill_recorded(RecordedDraw& out) const {
  out = RecordedDraw();
  out.vertex_hash = last_.vertex ? last_.vertex->key.hash : 0;
  out.pixel_hash = last_.pixel_analysis ? recorded_.pixel_hash : 0;
  out.vertex = last_.vertex;
  out.pixel = last_.pixel;
  out.vertex_analysis = last_.vertex_analysis;
  out.pixel_analysis = last_.pixel_analysis;
  out.state = last_.fixed.state;
  out.topology = recorded_.topology;
  std::memcpy(out.blend, recorded_.blend, sizeof(out.blend));
  out.stencil_reference = last_.fixed.stencil_reference;
  out.viewport = last_.host_viewport;
  out.scissor = last_.host_scissor;
  std::memcpy(out.ndc_scale, last_.viewport.ndc_scale, sizeof(out.ndc_scale));
  std::memcpy(out.ndc_offset, last_.viewport.ndc_offset, sizeof(out.ndc_offset));
  out.index = last_.index;
  out.guest_indexed = ((recorded_.initiator >> 6) & 3) == 0;  // VGT_DRAW_INITIATOR's source: 0 an index buffer
  out.guest_count = recorded_.initiator >> 16;
  out.first_vertex_address = recorded_.first_vertex_address;
  for (size_t i = 0; i < ranges_.ranges.size(); ++i) {
    const uint32_t begin = ranges_.ranges[i].start, end = begin + ranges_.ranges[i].length;
    resources::Range& read = out.reads[std::min<size_t>(i, 2)];
    read = i < 3 ? resources::Range{begin, end} : resources::Range{std::min(read.begin, begin), std::max(read.end, end)};
  }
  out.reads[3] = recorded_.indices;
  out.scale = recorded_.scale;
  out.guest_width = recorded_.guest_width;
  out.guest_height = recorded_.guest_height;
  out.constants = recorded_.constants;
  for (uint32_t s = 0; s < 2; ++s) out.textures[s] = recorded_.textures[s];
  out.sampled_count = recorded_.sampled_count;
  for (uint32_t i = 0; i < recorded_.sampled_count; ++i) out.sampled[i] = recorded_.sampled[i];
  out.vertex_count = last_.vertex_floats;
  out.pixel_count = last_.pixel_floats;
}

DrawResult HostDraws::replay(VkCommandBuffer cmd, const RecordedDraw& draw, const DrawOver& over) {
  ++stats_.replays;
  forget_last();
  last_.over = true;
  auto done = [&](DrawResult result) {
    if (!over.keep_open) end_pass(cmd);
    if (drawn(result)) ++stats_.replays_drawn;
    return finish(result);
  };
  if (!complete(over) || !draw.vertex) return done(DrawResult::kNoTargets);
  // What it binds must still be there, and stay until this submit has passed.
  if (!r_.constants->keep(draw.constants)) return done(DrawResult::kConstantsFull);
  if (draw.textures[0].set && !r_.sets->keep(draw.textures[0])) return done(DrawResult::kTextureSet);
  if (over.own_pixel && draw.textures[1].set && !r_.sets->keep(draw.textures[1])) return done(DrawResult::kTextureSet);
  if (!over.constants && !over.previous_values) return done(issue_over(cmd, draw, over));

  RecordedDraw changed = draw;
  uint32_t bytes[kConstantsBindings] = {};
  const void* data[kConstantsBindings] = {};
  if (over.constants) {
    if (!draw.system || (draw.vertex_count && !draw.vertex_values) || (draw.pixel_count && !draw.pixel_values)) {
      return done(DrawResult::kConstantsFull);  // nobody kept them
    }
    edited_ = *draw.system;
    bytes[kConstantsSystem] = sizeof(edited_);
    data[kConstantsSystem] = &edited_;
    const float* values[2] = {draw.vertex_values, draw.pixel_values};
    const uint32_t counts[2] = {draw.vertex_count, draw.pixel_count};
    const bf_shaders::ShaderAnalysis* analyses[2] = {draw.vertex_analysis, draw.pixel_analysis};
    const uint64_t hashes[2] = {draw.vertex_hash, draw.pixel_hash};
    for (uint32_t s = 0; s < 2; ++s) {
      if (!counts[s] || (s && !over.own_pixel)) continue;
      over_floats_[s].resize(256 * 4);
      std::memcpy(over_floats_[s].data(), values[s], 16 * size_t(counts[s]));
      DrawConstants c;
      c.stage = s;
      c.hash = hashes[s];
      c.analysis = analyses[s];
      c.values = reinterpret_cast<float*>(over_floats_[s].data());
      c.count = counts[s];
      c.system = &edited_;
      over.constants(over.context, c);
      bytes[kConstantsFloatVertex + s] = 16 * counts[s];
      data[kConstantsFloatVertex + s] = over_floats_[s].data();
    }
  }
  if (over.previous_values) {
    bytes[kConstantsPrevious] = 16 * draw.vertex_count;
    data[kConstantsPrevious] = over.previous_values;
  }
  if (!r_.constants->change(draw.constants, bytes, data, changed.constants)) return done(DrawResult::kConstantsFull);
  return done(issue_over(cmd, changed, over));
}

DrawResult HostDraws::issue_over(VkCommandBuffer cmd, const RecordedDraw& draw, const DrawOver& over) {
  const Pipelines::Shader* pixel = over.own_pixel ? draw.pixel : nullptr;
  const bool feature_module = !over.own_pixel && over.fragment;
  VkRenderPass pass = VK_NULL_HANDLE;
  VkFramebuffer framebuffer = VK_NULL_HANDLE;
  if (!over_pass(over, pass, framebuffer)) return DrawResult::kNoTargets;
  const FixedState state = state_over(draw.state, over, pixel || feature_module);
  const VkFormat formats[5] = {over.depth_only ? VK_FORMAT_UNDEFINED : over.color_format, VK_FORMAT_UNDEFINED,
                               VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED,
                               over.color_only ? VK_FORMAT_UNDEFINED : over.depth_format};
  const Pipelines::Shader& vertex = over.vertex ? *over.vertex : *draw.vertex;
  const Pipelines::Pipeline* pipeline =
      feature_module ? r_.pipelines->get_over(state, formats[0], formats[4], draw.topology, vertex, over.fragment,
                                              over.set_layout, pass, &last_.pipeline_refusal, over.samples)
                     : r_.pipelines->get(state, formats, draw.topology, vertex, pixel, pass, &last_.pipeline_refusal,
                                         over.samples);
  if (!pipeline) {
    if (last_.pipeline_refusal != Pipelines::Refusal::kCompiling) return DrawResult::kPipeline;
    struct {
      FixedState state;
      VkFormat formats[5];
      uint32_t topology, samples;
      const void *vertex, *pixel;
      uint64_t fragment;
    } key;
    std::memset(&key, 0, sizeof(key));
    key.state = state;
    std::memcpy(key.formats, formats, sizeof(formats));
    key.topology = draw.topology, key.samples = over.samples;
    key.vertex = &vertex, key.pixel = pixel, key.fragment = feature_module ? uint64_t(over.fragment) : 0;
    note_late_repeat(over.who, &key, sizeof(key));
    return DrawResult::kCompiling;
  }
  if (!feature_module && r_.matched && r_.matched->on()) r_.matched->drawn(*pipeline, nullptr, false);
  // The resolved textures it samples may have been drawn into since.
  Barriers together(*r_.device, cmd);
  for (uint32_t i = 0; i < draw.sampled_count; ++i) {
    const RecordedDraw::Sampled& s = draw.sampled[i];
    if (!resolved_sample_needs_barrier(*s.texture, s.packed)) continue;
    break_pass(cmd);
    resolved_use(cmd, *r_.device, *s.texture, s.packed, TargetUse::kSampled, &together);
    ++stats_.resolved_barriers;
  }
  together.record();
  if (r_.geometry->pending()) {
    break_pass(cmd);
    r_.geometry->before_draws(cmd);
  }
  for (const resources::Range& read : draw.reads) r_.uploads->use(read.begin, read.end);
  if (broken_ == framebuffer) after_break(cmd, over);
  begin_pass(cmd, pass, framebuffer, over.width, over.height);
  Binds b;
  b.pipeline = pipeline;
  b.constants = &draw.constants;
  b.sets[0] = draw.textures[0].set;
  if (feature_module) {
    b.sets[1] = over.set;
    b.offsets = over.set_offsets;
    b.offset_count = over.set_offsets ? over.set_offset_count : 0;
  } else if (pixel) {
    b.sets[1] = draw.textures[1].set;
  }
  b.blend = draw.blend;
  b.stencil_reference = 0;  // over_state: no stencil
  b.state = &state;
  b.index = &draw.index;
  bind(cmd, b);
  if (feature_module && over.push_size) {
    r_.device->fn.vkCmdPushConstants(cmd, pipeline->layout->layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, over.push_size,
                                     over.push);
  }
  set_area(cmd, over.viewport ? *over.viewport : draw.viewport, over.scissor ? on_target(*over.scissor) : draw.scissor);
  issue(cmd, draw.index);
  return DrawResult::kDrawn;
}

void HostDraws::note_late_repeat(const char* who, const void* key, size_t bytes) {
  const uint64_t frame = r_.targets->frame();
  auto one = std::ranges::find(late_repeats_, who, &LateRepeats::who);
  if (one == late_repeats_.end()) one = late_repeats_.insert(late_repeats_.end(), LateRepeats{who});
  ++one->draws;
  if (one->frame != frame) ++one->pictures, one->frame = frame;
  if (late_keys_.size() >= 4096) late_keys_.clear();
  LateKey& k = late_keys_[std::hash<std::string_view>{}({static_cast<const char*>(key), bytes}) + uintptr_t(who)];
  const auto now = std::chrono::steady_clock::now();
  // (A feature lets its pipelines go when the picture gets another size: then it begins anew.)
  if (now - k.last > std::chrono::seconds(2)) k = {now, now, 0, 0};
  if (k.frame != frame) ++k.pictures, k.frame = frame;
  k.last = now;
  one->longest_pictures = std::max(one->longest_pictures, k.pictures);
  one->longest_ms = std::max(one->longest_ms, std::chrono::duration<double, std::milli>(now - k.first).count());
}

const Pipelines::Pipeline* HostDraws::need(const Recipe& d, const Pipelines::Pipeline& own,
                                           const MatchedPipelines::Match* match, uint64_t frame) {
  // To make both would only take longer.
  const bool twin_comes = match && match->comes();
  if (!twin_comes) r_.pipelines->hurry(own);
  const Pipelines::Pipeline* const made = Pipelines::answer(own, &last_.pipeline_refusal);
  if (made) return made;
  if (twin_comes) last_.pipeline_refusal = Pipelines::Refusal::kCompiling;
  if (last_.pipeline_refusal != Pipelines::Refusal::kCompiling || !options_.wait.on || d.empty_viewport ||
      d.empty_scissor) {
    return nullptr;
  }
  const DrawOptions::PipelineWait& w = options_.wait;
  constexpr double kLongest = 3000.0;     // kPipelineWaitLimit
  constexpr uint64_t kFirstFrames = 2;    // a target older than this is not new (D128)
  if (frame != wait_frame_) {
    wait_frame_ = frame;
    frame_waited_ms_ = 0.0;
  }
  const bool offscreen = d.sized->guest_width != w.output_width || d.sized->guest_height != w.output_height;
  double ms = std::min(w.frame_ms - frame_waited_ms_, kLongest);
  if (d.sized->again) ms = std::min(ms, w.again_ms - frame_waited_ms_);
  if (r_.targets->frame() - d.sized->created > kFirstFrames) {
    ms = std::min((offscreen ? w.offscreen_ms : std::min(w.scene_ms, 50.0)) - frame_waited_ms_, kLongest);
  }
  if (!(ms > 0.0)) return nullptr;
  double before = 0.0;
  if (before_wait_) {
    const auto begun = std::chrono::steady_clock::now();
    before_wait_(before_wait_context_);
    before = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count();
  }
  double waited = 0.0;
  const Pipelines::Pipeline* const pipeline =
      r_.pipelines->wait_for(own, ms, &last_.pipeline_refusal, &waited, [&] { return twin_comes && !match->comes(); });
  if (twin_comes && !pipeline) last_.pipeline_refusal = Pipelines::Refusal::kCompiling;
  waited += before;
  frame_waited_ms_ += waited;
  ++stats_.waits;
  stats_.waited_ms += waited;
  stats_.longest_wait_ms = std::max(stats_.longest_wait_ms, waited);
  return pipeline;
}

DrawResult HostDraws::choose_shaders(const DrawCall& call, const FixedRegisters& regs, bool ahead, Recipe& r) {
  // D92 (task T-0223): NativeXRenderer's ExecuteDraw takes the target of every surface bound (TargetFor) before any
  // check of its draw path, with or without a color surface bound: a depth surface bound alone is marked a shadow map
  // here even when the draw goes no further or does not use depth. (The mark stays for good, so once for a recipe is
  // enough.)
  if (!ahead) r_.targets->kind_for(call.surfaces[4], depth_binding(call));

  // 1. The EDRAM mode.
  const uint32_t edram = regs.edram_mode & 7;
  if (edram != kColorDepth && edram != kDepthOnly) return DrawResult::kEdramMode;

  // 2. The shaders, by their analysis records.
  r.vertex_analysis = r_.set->FindAnalysis({uint8_t(bf_shaders::ShaderType::kVertex), call.vertex_hash});
  if (!r.vertex_analysis) return DrawResult::kNoVertexShader;
  if (r.vertex_analysis->memexport_eM_written) return DrawResult::kMemoryExport;
  if (!rasterization(regs, false, 0).rasterizes) return DrawResult::kNoRasterization;
  if (edram == kColorDepth && call.pixel_loaded) {
    r.pixel_analysis = r_.set->FindAnalysis({uint8_t(bf_shaders::ShaderType::kPixel), call.pixel_hash});
    if (!r.pixel_analysis) return DrawResult::kNoPixelShader;
    if (r.pixel_analysis->memexport_eM_written) return DrawResult::kMemoryExport;
  }
  return DrawResult::kDrawn;
}

DrawResult HostDraws::primitives(const DrawCall& call, bool ahead, HostDraw& host, Refusal& refusal) {
  const bf::device::State& state = *call.state;
  GuestDraw guest = call.part.draw;
  guest.reset_index = state.geometry.restart_index.value;
  guest.mode_control = state.raster.control.value;
  guest.output_path = state.tessellation.output_path.value;
  guest.hos_control = state.tessellation.control.value;
  if (ahead) {
    const bool drawn = r_.primitives->host_kind(guest, host.host_type, host.vertex_shader, &refusal);
    return drawn ? DrawResult::kDrawn : DrawResult::kPrimitives;
  }
  if (!r_.primitives->process(guest, r_.memory.data, host, &refusal)) return DrawResult::kPrimitives;
  return host.host_count ? DrawResult::kDrawn : DrawResult::kNoVertices;
}

DrawResult HostDraws::choose_state(const DrawCall& call, const FixedRegisters& regs, const DrawOver* over, bool ahead,
                                   const HostDraw& host, Recipe& r) {
  if (!host_topology(host.host_type, r.topology)) return DrawResult::kTopology;

  // 4. The modifications and the translations.
  const uint32_t initiator = call.part.draw.initiator;
  bf_shaders::DrawInputs inputs;
  inputs.regs.sq_program_cntl = call.program_control;
  inputs.regs.sq_context_misc = call.context_misc;
  inputs.regs.sq_interpolator_cntl = call.interpolator_control;
  inputs.regs.pa_cl_clip_cntl = regs.clip_control;
  inputs.regs.vgt_draw_initiator = initiator;
  inputs.regs.rb_modecontrol = regs.edram_mode;
  inputs.regs.rb_surface_info = regs.surface_info;
  inputs.regs.rb_colorcontrol = regs.color_control;
  inputs.regs.rb_color_mask = regs.color_mask;
  for (uint32_t i = 0; i < 4; ++i) inputs.regs.rb_color_info[i] = regs.color_info[i];
  inputs.host_vertex_shader_type = uint32_t(host.vertex_shader);
  inputs.param_gen_texel_centre = options_.param_gen_texel_centre;
  inputs.nan_clip = options_.nan_clip;  // D256 and D411
  inputs.target_reduced = r_.targets->full();
  const bf_shaders::DrawModifications mods =
      bf_shaders::ChooseModifications(*r.vertex_analysis, r.pixel_analysis, inputs);
  r.nan_clip = (mods.vertex & kVertexNanClip) != 0;
  if (!mods.pixel_shader_used) r.pixel_analysis = nullptr;
  const bf_shaders::ShaderAnalysis* const pixel_analysis = r.pixel_analysis;
  auto shader_of = [&](const bf_shaders::TranslationKey& key, const Pipelines::Shader*& shader) {
    bool known = false;
    shader = r_.pipelines->find_shader(key, &known);
    if (!known) {
      const std::vector<uint8_t>* spirv = r_.set->Find(key);
      if (!spirv) return DrawResult::kNoTranslation;
      shader = r_.pipelines->shader(key, spirv->data(), spirv->size());
    }
    return shader ? DrawResult::kDrawn : DrawResult::kShaderModule;
  };
  r.vertex_key = {uint8_t(bf_shaders::ShaderType::kVertex), call.vertex_hash, mods.vertex};
  DrawResult made = shader_of(r.vertex_key, r.vertex);
  if (made != DrawResult::kDrawn) return made;
  // T-0264: a draw_over with the feature's module has it in place of the pixel shader; the draw's pixel analysis still
  // decides everything else (the modifications above, the rasterization, the system constants), so the vertex shader
  // and its constants are the draw's.
  if (pixel_analysis && (!over || over->own_pixel)) {
    r.pixel_key = {uint8_t(bf_shaders::ShaderType::kPixel), call.pixel_hash, mods.pixel};
    made = shader_of(r.pixel_key, r.pixel);
    if (made != DrawResult::kDrawn) return made;
  }

  // 5. The targets and the fixed state.
  r.raster = rasterization(regs, pixel_analysis != nullptr, pixel_analysis ? pixel_analysis->writes_color_targets : 0);
  const Rasterization& raster = r.raster;
  VkFormat formats[5] = {};
  uint32_t samples[5] = {};
  uint32_t bound = 0;
  auto take = [&](uint32_t slot, TargetKind kind) {
    if (ahead) {
      if (r_.targets->expect(call.surfaces[slot], kind, formats[slot], samples[slot])) bound |= 1u << slot;
      return;
    }
    Target* const t = r.asked[slot] = r_.targets->get(call.surfaces[slot], kind);
    if (!t) return;
    formats[slot] = t->format;
    samples[slot] = t->msaa ? t->msaa_samples : 1;
    bound |= 1u << slot;
  };
  for (uint32_t i = 0; i < 4; ++i) {
    if ((raster.color_mask >> (4 * i)) & 0xF) take(i, TargetKind::kRender);
  }
  if (raster.uses_depth) take(4, r_.targets->kind_of(call.surfaces[4], depth_binding(call)));
  if (!bound) return DrawResult::kNoTargets;
  // The target the draw's size and scale come from: the first color target drawn, else depth.
  r.sized = r.asked[std::countr_zero(bound)];
  // The scale is the bias's alone, whose values are no part of the pipeline.
  const float scale = r.sized ? std::max(r.sized->scale.x, r.sized->scale.y) : 1.0f;
  if (!fixed_state(regs, raster, bound, scale, options_.caps, r.fixed)) return DrawResult::kNoTargets;
  const FixedState& state = r.fixed.state;
  // Host MSAA (task T-0222, NativeXRenderer's DrawInternal and MsaaDrawView): into the targets' twins when every
  // target the draw binds has one, of one sample count; else into their images. A draw_over (T-0264) draws into the
  // feature's own target, one sample.
  uint32_t msaa = 0;
  bool msaa_alike = true;
  auto bind = [&](uint32_t slot) {
    r.targets[slot] = r.asked[slot];
    r.formats[slot] = formats[slot];
    r.twins |= samples[slot] > 1;
    if (msaa && msaa != samples[slot]) msaa_alike = false;
    msaa = samples[slot];
  };
  for (uint32_t i = 0; i < state.color_targets; ++i) {
    if ((r.fixed.color_mask >> (4 * i)) & 0xF) bind(i);
  }
  if (state.depth_target) bind(4);
  r.samples = over ? over->samples : msaa_alike && msaa > 1 ? msaa : 1;
  if (ahead) return DrawResult::kDrawn;
  const bf_shaders::ShaderAnalysis* const analyses[2] = {r.vertex_analysis, r.pixel_analysis};
  for (uint32_t s = 0; s < 2; ++s) {
    if (!analyses[s]) continue;
    r.float_count[s] = packed_floats(*analyses[s]);
    r.float_groups[s] = float_groups(*analyses[s]);
    if (r.float_count[s]) r.light[s] = light_shader(s ? call.pixel_hash : call.vertex_hash, s);
  }
  r.particle_light = r.pixel_analysis && call.pixel_hash == ParticleLight::kPixelShader;
  r.vertex_constants = vertex_constants(*r.vertex_analysis);
  if (!over) {
    if (!pass_again(r)) return DrawResult::kNoTargets;
  }
  const uint32_t dc = raster.depth_control;
  r.depth_writes = (((dc >> 1) & 1) && ((dc >> 2) & 1)) || (dc & 1);
  r.alpha_blended = alpha_to_coverage_blended(regs, pixel_analysis != nullptr, options_.caps);
  r.may_fill = r.vertex_key.hash == kFillShader && !over && r.samples == 1 && !r.twins && r.targets[0] && r.pixel &&
               r.topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST &&
               may_fill(regs, state, *r.vertex_analysis, pixel_analysis);

  // The viewport and the scissor, in guest pixels, then on the host at the target's scale.
  r.viewport = viewport(regs, dc, pixel_analysis && pixel_analysis->writes_depth);
  if (options_.partition_overlap > 0.0f) {
    const auto overlaps = [&](bool heightmap) {
      return terrain_overlap(state.depth_test, state.depth_write, state.color_targets && state.targets[0].enable,
                             heightmap, pixel_analysis != nullptr, call.pixel_hash);
    };
    r.overlaps = overlaps(false);
    r.overlaps_by_height = !r.overlaps && overlaps(true) && one_texture(r.vertex->info.textures);
    if (r.overlaps) widen_partition(r.viewport, options_.partition_overlap);
  }
  r.scissor = scissor(regs);
  r.empty_viewport = !r.viewport.xy_extent[0] || !r.viewport.xy_extent[1];
  r.empty_scissor = !r.scissor.extent[0] || !r.scissor.extent[1];
  host_area(r.viewport, r.scissor, r.sized->scale, r.host_viewport, r.host_scissor);
  r.jitters = r.sized->kind == TargetKind::kRender && r_.targets->output_size(*r.sized);
  return DrawResult::kDrawn;
}

DrawResult HostDraws::choose(const DrawCall& call, const DrawOver* over, bool ahead, HostDraw& host, Refusal& refusal,
                             Recipe& r) {
  const FixedRegisters regs = fixed_registers(*call.state, call.program_control, call.part.draw.initiator);
  DrawResult result = choose_shaders(call, regs, ahead, r);
  if (result == DrawResult::kDrawn) result = primitives(call, ahead, host, refusal);
  return result == DrawResult::kDrawn ? choose_state(call, regs, over, ahead, host, r) : result;
}

bool HostDraws::ask(const DrawCall& call) {
  if (!r_.device || !call.state) return false;
  Recipe r;
  HostDraw host;
  Refusal why = Refusal::kNone;
  if (choose(call, nullptr, true, host, why, r) != DrawResult::kDrawn) return false;
  const VkRenderPass pass = r_.targets->render_pass(r.formats, r.samples);
  if (!pass) return false;
  const Pipelines::Pipeline* const own =
      r_.pipelines->look(r.fixed.state, r.formats, r.topology, *r.vertex, r.pixel, pass, nullptr, r.samples);
  if (!own) return false;
  if (own->made() || (r_.matched && r_.matched->hurry(*own))) return true;
  r_.pipelines->hurry(*own);
  return own->status.load(std::memory_order_acquire) != 2;
}

bool HostDraws::comes(const Recipe& r, const Pipelines::Shader* pixel, uint32_t samples) {
  if (pixel == r.pixel && samples == r.samples) return false;  // as it is drawn now
  const VkRenderPass pass = r_.targets->render_pass(r.formats, samples);
  if (!pass) return false;
  const Pipelines::Pipeline* const own =
      r_.pipelines->look(r.fixed.state, r.formats, r.topology, *r.vertex, pixel, pass, nullptr, samples);
  if (!own || own->status.load(std::memory_order_acquire) != 0) return false;
  if (r.twin.match && r_.matched && r_.matched->on()) {  // as match has it
    bf_shaders::PixelState state;
    state.flags = r.twin.flags;
    std::memcpy(state.color_exp_bias, r.twin.bias, sizeof(uint32_t) * r.fixed.state.color_targets);
    const MatchedPipelines::Match* const twin = r_.matched->find(*own, r.twin.facts, state);
    if (twin->now()) return false;
    if (twin->comes()) return true;
  }
  r_.pipelines->hurry(*own);
  return true;
}

uint32_t HostDraws::foresee(uint32_t samples, bool full) {
  if (!r_.device || !r_.pipelines || !r_.pipelines->threads()) return 0;
  constexpr uint64_t kLately = 240;                                       // frames
  constexpr uint64_t kGivesPosition = 1ull << 40, kReduced = 1ull << 50;  // of the pixel shaders (modification.cpp)
  uint32_t coming = 0;
  for (const Recipe& r : recipes_) {
    if (!r.pipeline || r.touched == ~uint64_t(0) || r.touched + kLately < r_.targets->frame()) continue;
    bool whole = true;  // all its targets are the picture's, which alone have twins, and full ones
    for (const Target* const t : r.targets) {
      if (!t) continue;
      whole &= (t->kind == TargetKind::kRender || t->kind == TargetKind::kFull) && r_.targets->output_size(*t);
    }
    if (!whole) continue;
    coming += comes(r, r.pixel, samples);
    if (!full || !r.pixel || !(r.pixel_key.modification & kGivesPosition)) continue;
    bf_shaders::TranslationKey key = r.pixel_key;
    key.modification ^= kReduced;
    bool known = false;
    const Pipelines::Shader* pixel = r_.pipelines->find_shader(key, &known);
    if (!known) {
      const std::vector<uint8_t>* const spirv = r_.set->Find(key);
      if (spirv) pixel = r_.pipelines->shader(key, spirv->data(), spirv->size());
    }
    if (pixel) coming += comes(r, pixel, 1);
  }
  return coming;
}

bool HostDraws::pass_again(Recipe& r) {
  r.pass = r_.targets->pass(r.targets, r.targets[4], r.samples);
  const bool made = r.pass.pass && r.pass.framebuffer;
  r.moves = made ? moves_of(r.targets) : ~uint64_t(0);  // without one the next draw asks again
  r.moves_at = made ? r_.targets->moves() : ~uint64_t(0);
  return made;
}

bool HostDraws::fills_target(const Recipe& d, const Target& target, const uint32_t (&fetch)[32][6]) const {
  const HostDraw& h = last_.primitives;
  const SystemConstants& c = *last_.system;
  if (h.source != IndexSource::kNone || h.vertex_shader != VertexShaderType::kVertex || h.host_count != kFillVertices) {
    return false;
  }
  uint32_t word0, word1;
  vertex_fetch_words(fetch, kFillFetch, word0, word1);
  const uint64_t first = uint32_t(c.vertex_base_index) & 0xFFFFFF;
  const uint64_t at = (word0 & ~3u) & (kGuestMemoryBytes - 1);
  const uint64_t begin = at + first * kFillVertexBytes, end = begin + kFillVertices * kFillVertexBytes;
  // Vertices in the console's byte order, which the shader turns round, and all of them there.
  if ((word0 & 3) != 3 || (word1 & 3) != 2 || end > at + uint64_t(word1 >> 2 & 0xFFFFFF) * 4) return false;
  if (first < c.vertex_index_min || first + kFillVertices - 1 > c.vertex_index_max) return false;
  if (!r_.memory.data || end > r_.memory.size) return false;
  FillDraw f;
  f.vertices = r_.memory.data + begin;
  float floats[kFillFloats][4];
  if (packed_[0]) {
    std::memcpy(floats, floats_[0].data(), sizeof(floats));
  } else {
    pack_float_constants(*d.vertex_analysis, last_registers_[0], reinterpret_cast<uint32_t*>(floats));
  }
  std::memcpy(f.c0, floats[0], sizeof(f.c0));
  std::memcpy(f.c255, floats[1], sizeof(f.c255));
  std::memcpy(f.ndc_scale, c.ndc_scale, sizeof(f.ndc_scale));
  std::memcpy(f.ndc_offset, c.ndc_offset, sizeof(f.ndc_offset));
  f.viewport = last_.host_viewport;
  f.scissor = last_.host_scissor;
  f.width = target.width, f.height = target.height;
  return fills(f);
}

bool HostDraws::begin_colors(VkCommandBuffer cmd, Recipe& d, bool only, Target* const* targets,
                             const Targets::Pass& pass, const uint32_t (&fetch)[32][6], Barriers& together) {
  const uint64_t moves = r_.targets->moves();
  for (uint32_t i = 0; i < 4; ++i) {
    Target* const t = targets[i];
    if (!t || !t->notes) continue;
    if (only && d.may_fill && t == d.targets[0] && fills_target(d, *t, fetch)) {
      r_.given->clear(*t, true);
      continue;
    }
    if (Given::needs_keep(*t)) together.record();  // the copy comes behind the barriers of this draw's textures
    r_.given->keep(cmd, *t);
  }
  if (moves == r_.targets->moves()) return true;
  if (&pass != &wide_pass_) return pass_again(d);
  wide_pass_ = r_.targets->pass(wide_targets_, wide_targets_[4]);
  return wide_pass_.pass && wide_pass_.framebuffer;
}

bool HostDraws::wider(const Recipe& d) {
  if (!wide_passes_ || d.twins || (open_.pass == d.pass.pass && open_.framebuffer == d.pass.framebuffer)) return false;
  if (open_.by && open_.width == d.pass.width && open_.height == d.pass.height) {
    bool all = true;
    for (uint32_t i = 0; i < 5; ++i) all &= !d.targets[i] || d.targets[i] == open_.targets[i];
    if (all) {
      wide_pass_ = {open_.pass, open_.framebuffer, open_.width, open_.height};
      std::memcpy(wide_targets_, open_.targets, sizeof(wide_targets_));
      return true;
    }
  }
  if (!d.more) return false;
  // It begins a pass. One more target must cost nothing: no copy of what a texture shows of it, and no change of its
  // layout, unless it is to be cleared, which is best done here.
  for (uint32_t i = 0; i < 5; ++i) {
    const Target* const t = d.ahead[i];
    if (!t || t == d.targets[i]) continue;
    if (t->msaa || !(t->waiting || t->attached()) || Given::needs_keep(*t)) return false;
  }
  wide_pass_ = r_.targets->pass(d.ahead, d.ahead[4]);
  std::memcpy(wide_targets_, d.ahead, sizeof(wide_targets_));
  return wide_pass_.framebuffer && wide_pass_.width == d.pass.width && wide_pass_.height == d.pass.height;
}

const Pipelines::Pipeline* HostDraws::wide_pipeline(Recipe& d) {
  VkFormat formats[5];
  for (uint32_t i = 0; i < 5; ++i) formats[i] = wide_targets_[i] ? wide_targets_[i]->format : VK_FORMAT_UNDEFINED;
  if (!d.wide || std::memcmp(d.wide_formats, formats, sizeof(formats))) {
    std::memcpy(d.wide_formats, formats, sizeof(formats));
    d.wide = r_.pipelines->look(wide_state(d.fixed.state, formats), formats, d.topology, *d.vertex, d.pixel,
                                wide_pass_.pass);
    d.wide_twin = Twin();
  }
  return d.wide;
}

void HostDraws::not_wide_enough(const Recipe& d) {
  if (d.twins || open_.width != d.pass.width || open_.height != d.pass.height) return;
  Target* all[5];
  bool more = false;
  for (uint32_t i = 0; i < 5; ++i) {
    if (open_.targets[i] && d.targets[i] && open_.targets[i] != d.targets[i]) return;  // another picture
    all[i] = open_.targets[i] ? open_.targets[i] : d.targets[i];
    more |= !open_.targets[i] && all[i];
  }
  if (!more) return;  // its pipeline was not there yet
  std::memcpy(open_.by->ahead, all, sizeof(all));
  open_.by->more = true;
}

void HostDraws::drop_recipes() {
  if (!recipes_.empty()) ++stats_.recipe_drops;
  open_.by = nullptr;
  recipe_table_.clear();
  recipes_.clear();
  recipe_ = nullptr;
  last_of_ = nullptr;
  sent_.recipe = nullptr;
}

uint64_t HostDraws::recipe_hash() const {
  const RecipeKey& k = recipe_key_;
  uint64_t h = hash_mix(recipe_hashes_[0] ^ kHashMix[0], recipe_hashes_[1] ^ kHashMix[1]);
  h = hash_mix(h ^ k.vertex_hash, kHashMix[1]);
  h = hash_mix(h ^ k.pixel_hash, kHashMix[2]);
  h = hash_mix(h ^ (uint64_t(k.program_control) << 32 | k.context_misc), kHashMix[1]);
  return hash_mix(h ^ (uint64_t(k.interpolator_control) << 32 | k.draw), kHashMix[2]) | 1;
}

HostDraws::Recipe* HostDraws::known(const DrawCall& call) {
  const bf::device::State& state = *call.state;
  const RecipeOptions options{options_.caps, options_.param_gen_texel_centre, options_.nan_clip,
                              options_.partition_overlap};
  if (recipes_at_ != r_.targets->generation() || !(options == recipe_options_)) {
    drop_recipes();
    recipes_at_ = r_.targets->generation();
    recipe_options_ = options;
  }
  bool same = true;
  RecipeKey& key = recipe_key_;
  const uint32_t hos_control = state.tessellation.control.value;
  if ((stale_.lines & kRegisterLines) ||
      ((stale_.lines & kFewRegisterLines) &&
       (state.view.window_offset.value != key.registers.window_offset || hos_control != key.hos_control ||
        state.tessellation.output_path.value != key.registers.output_path ||
        state.programs.mode.value != key.registers.edram_mode))) {
    const FixedRegisters registers = fixed_registers(state, 0, 0);
    if (!alike(registers, key.registers) || hos_control != key.hos_control) {
      key.registers = registers;
      key.hos_control = hos_control;
      static_assert(offsetof(RecipeKey, registers) == 0 && offsetof(RecipeKey, hos_control) == sizeof(registers));
      recipe_hashes_[0] = hash_key(reinterpret_cast<const uint32_t*>(&key), sizeof(registers) / 4 + 1);
      same = false;
    }
  }
  if (stale_.surfaces) {
    uint32_t words[25];
    surface_words(call.surfaces, words);
    if (!alike(words, key.surfaces)) {
      std::memcpy(key.surfaces, words, sizeof(words));
      recipe_hashes_[1] = hash_key(words, 25);
      same = false;
    }
  }
  if (stale_.programs &&
      (key.vertex_hash != call.vertex_hash || key.pixel_hash != call.pixel_hash ||
       key.program_control != call.program_control || key.context_misc != call.context_misc ||
       key.interpolator_control != call.interpolator_control)) {
    key.vertex_hash = call.vertex_hash;
    key.pixel_hash = call.pixel_hash;
    key.program_control = call.program_control;
    key.context_misc = call.context_misc;
    key.interpolator_control = call.interpolator_control;
    same = false;
  }
  // The upper half of the initiator is the count, which decides nothing here.
  const uint32_t draw =
      (call.part.draw.initiator & 0xFFFF) | uint32_t(call.pixel_loaded) << 16 | uint32_t(r_.targets->full()) << 17;
  if (key.draw != draw) {
    key.draw = draw;
    same = false;
  }
  stale_.lines = 0;
  stale_.surfaces = stale_.programs = false;
  if (same && recipe_) {
    ++stats_.recipes_same;
    return recipe_;
  }
  recipe_ = recipe_table_.find(recipe_hash(), [&](const Recipe& r) { return alike(r.key, key); });
  stats_.recipes_found += recipe_ != nullptr;
  return recipe_;
}

void HostDraws::check_recipe(const DrawCall& call, const HostDraw& host, const Recipe& kept) {
  const FixedRegisters regs = fixed_registers(*call.state, call.program_control, call.part.draw.initiator);
  Recipe now;
  DrawResult result = choose_shaders(call, regs, false, now);
  if (result == DrawResult::kDrawn) result = choose_state(call, regs, nullptr, false, host, now);
  const char* differs = nullptr;
  if (result != DrawResult::kDrawn) {
    differs = draw_result_name(result);
  } else if (now.vertex_analysis != kept.vertex_analysis || now.pixel_analysis != kept.pixel_analysis ||
             now.vertex != kept.vertex || now.pixel != kept.pixel || !(now.vertex_key == kept.vertex_key) ||
             !(now.pixel_key == kept.pixel_key) || now.nan_clip != kept.nan_clip || now.topology != kept.topology) {
    differs = "shaders";
  } else if (!alike(now.fixed.state, kept.fixed.state) || now.fixed.color_mask != kept.fixed.color_mask ||
             now.fixed.stencil_reference != kept.fixed.stencil_reference || now.alpha_blended != kept.alpha_blended ||
             now.raster.polygonal != kept.raster.polygonal || now.raster.depth_control != kept.raster.depth_control ||
             now.may_fill != kept.may_fill) {
    differs = "state";
  } else if (std::memcmp(now.targets, kept.targets, sizeof(now.targets)) ||
             std::memcmp(now.asked, kept.asked, sizeof(now.asked)) || now.sized != kept.sized ||
             std::memcmp(now.formats, kept.formats, sizeof(now.formats)) || now.samples != kept.samples ||
             now.twins != kept.twins || now.depth_writes != kept.depth_writes || now.pass.pass != kept.pass.pass ||
             now.pass.framebuffer != kept.pass.framebuffer) {
    differs = "targets";
  } else if (!alike(now.viewport, kept.viewport) || !alike(now.scissor, kept.scissor) ||
             !same(now.host_viewport, kept.host_viewport) || !same(now.host_scissor, kept.host_scissor) ||
             now.overlaps != kept.overlaps || now.overlaps_by_height != kept.overlaps_by_height ||
             now.empty_viewport != kept.empty_viewport || now.empty_scissor != kept.empty_scissor) {
    differs = "area";
  } else if (kept.pipeline) {
    if (r_.pipelines->look(now.fixed.state, now.formats, now.topology, *now.vertex, now.pixel, now.pass.pass, nullptr,
                           now.samples) != kept.pipeline) {
      differs = "pipeline";
    } else if (kept.wide && r_.pipelines->look(wide_state(now.fixed.state, kept.wide_formats), kept.wide_formats,
                                               now.topology, *now.vertex, now.pixel,
                                               r_.targets->render_pass(kept.wide_formats)) != kept.wide) {
      differs = "pipeline in a pass with more targets";
    }
  }
  if (!differs || ++broken_kept_ > 20) return;
  backend::log(1, "a draw (shaders %016llX %016llX) was given a kept recipe that is not its own: %s",
               (unsigned long long)call.vertex_hash, (unsigned long long)call.pixel_hash, differs);
}

DrawResult HostDraws::decide(const DrawCall& call, const DrawOver* over, Recipe*& out) {
  Recipe* r = over ? nullptr : known(call);
  if (r) {
    HostDraw& host = last_.primitives;
    const DrawResult result = primitives(call, false, host, last_.refusal);
    if (result != DrawResult::kDrawn) {
      const HostDraw refused = result == DrawResult::kPrimitives ? HostDraw() : host;
      const Refusal why = last_.refusal;
      forget_last();
      last_.primitives = refused;
      last_.refusal = why;
      return result;
    }
    if (r->moves_at != r_.targets->moves()) {
      if (r->moves != moves_of(r->targets) && !pass_again(*r)) {
        const HostDraw refused = host;
        forget_last();
        last_.primitives = refused;
        return DrawResult::kNoTargets;
      }
      r->moves_at = r_.targets->moves();
    }
    if (finder_) check_recipe(call, host, *r);
  } else {
    HostDraw host;
    Refusal why = Refusal::kNone;
    own_ = Recipe();
    const DrawResult result = choose(call, over, false, host, why, own_);
    if (result != DrawResult::kDrawn) {
      forget_last();
      take_recipe(own_);
      last_of_ = nullptr;
      last_.primitives = host;
      last_.refusal = why;
      last_.over = over != nullptr;
      return result;
    }
    last_.primitives = host;
    r = &own_;
    if (!over) {
      if (recipes_.size() >= most_recipes) drop_recipes();
      own_.key = recipe_key_;
      r = recipe_ = &recipes_.emplace_back(own_);
      recipe_table_.add(recipe_hash(), r);
      ++stats_.recipes_made;
    }
    last_of_ = nullptr;  // own_ is another one each time
  }
  if (r->touched != r_.targets->frame()) {
    r->touched = r_.targets->frame();
    for (Target* t : r->asked) {
      if (t) r_.targets->touch(*t);
    }
  }
  if (last_of_ != r) take_recipe(*r);
  out = r;
  return DrawResult::kDrawn;
}

DrawResult HostDraws::record(VkCommandBuffer cmd, const DrawCall& call, const DrawOver* over) {
  const bf::device::State& state = *call.state;
  begin_last();
  if (over) {
    last_.over = true;
    if (!complete(*over)) {
      forget_last();
      last_.over = true;
      return finish(DrawResult::kNoTargets);
    }
  }
  // Pointers into the registry may not live past a frame: forget what an earlier draw looked up.
  r_.views->forget_viewed();

  // 1 to 5. What it is drawn with.
  Recipe* recipe = nullptr;
  const DrawResult chosen = decide(call, over, recipe);
  stats_.nan_clips += last_.nan_clip;
  if (chosen != DrawResult::kDrawn) return finish(chosen);
  const Recipe& d = *recipe;
  const uint32_t initiator = call.part.draw.initiator;
  const HostDraw& host = last_.primitives;
  FixedDraw& fixed = last_.fixed;
  const bf_shaders::ShaderAnalysis* const vertex_analysis = d.vertex_analysis;
  const bf_shaders::ShaderAnalysis* const pixel_analysis = d.pixel_analysis;
  const Pipelines::Shader* const vertex = d.vertex;
  const Pipelines::Shader* pixel = d.pixel;
  const bool multisampled = d.samples > 1;
  if (!over && d.twins) {
    // The twins or the images are brought up to date first; those copies go outside the render pass.
    bool copies = false;
    for (Target* t : d.targets) copies |= Targets::msaa_draw_needs_copy(t, multisampled);
    if (copies) break_pass(cmd);
    for (uint32_t i = 0; i < 5; ++i) {
      if (d.targets[i]) r_.targets->msaa_draw_view(cmd, d.targets[i], multisampled, i < 4 || d.depth_writes);
    }
  }
  if (Target* const depth = over ? nullptr : d.targets[4]; depth && depth->notes && r_.given) {
    // When a texture shows what it has (given.h), it goes on in another image, with a copy outside the render pass.
    if (Given::needs_keep(*depth)) break_pass(cmd);
    if (r_.given->keep(cmd, *depth) && !pass_again(*recipe)) return finish(DrawResult::kNoTargets);
  }
  const uint32_t(&fetch)[32][6] = fetch_words(state);
  if (d.overlaps_by_height && terrain_height_binding(vertex->info.textures, fetch)) {
    widen_partition(last_.viewport, options_.partition_overlap);
    last_.host_viewport.minDepth = last_.viewport.z_min;
    last_.host_viewport.maxDepth = last_.viewport.z_max;
    last_.terrain_overlap = true;
    last_of_ = nullptr;  // the heightmap is not of the recipe
  }
  stats_.terrain_overlaps += last_.terrain_overlap;

  // The features' hooks (task T-0226): what they are told, and the classes of the draw, once one of them is told
  // anything. A draw_over is not told.
  const uint32_t calls = over ? 0 : hook_calls_;
  DrawHookInfo hook_info;
  bool classes_asked = false;
  if (calls) {
    hook_info.call = &call;
    hook_info.last = &last_;
    hook_info.vertex_analysis = vertex_analysis;
    hook_info.pixel_analysis = pixel_analysis;
    hook_info.stages[0] = &vertex->info;
    hook_info.stages[1] = pixel ? &pixel->info : nullptr;
    static const std::vector<VertexRange> kNone;  // they are known from step 7 on
    hook_info.ranges = &kNone;
    hook_info.memory = r_.memory;
    hook_info.fetch = fetch;
  }
  auto classify = [&] {
    if (classes_asked) return;
    classes_asked = true;
    uint32_t classes = 0;
    if (classifier_ && classifier_->classes(hook_info, classes)) {
      last_.classified = true;
      last_.classes = classes;
      ++stats_.classified;
    }
    hook_info.classified = last_.classified;
    hook_info.classes = last_.classes;
  };

  // The pipeline: a hook's choice when it is ready, else the draw's own.
  const Pipelines::Pipeline* pipeline = nullptr;
  if ((calls & kHookChoose) && !d.empty_viewport && !d.empty_scissor) {
    classify();
    DrawChoice choice;
    choice.pixel = pixel;
    choice.state = fixed.state;
    for (const Hook& h : hooks_) {
      if (h.calls & kHookChoose) h.hook->choose(hook_info, choice);
    }
    choice.state.color_targets = fixed.state.color_targets;
    choice.state.depth_target = fixed.state.depth_target;
    if ((choice.pixel != pixel || std::memcmp(&choice.state, &fixed.state, sizeof(FixedState))) &&
        !choice.pixel == !pixel) {
      ++stats_.choices;
      Pipelines::Refusal why = Pipelines::Refusal::kNone;
      pipeline = r_.pipelines->get(choice.state, d.formats, d.topology, *vertex, choice.pixel, d.pass.pass, &why,
                                   d.samples);
      if (pipeline) {
        last_of_ = nullptr;
        pixel = choice.pixel;
        last_.pixel = pixel;
        hook_info.stages[1] = pixel ? &pixel->info : nullptr;
        fixed.state = choice.state;
        last_.chosen = true;
        ++stats_.choices_drawn;
      }
    }
  }
  const auto not_there = [&] {
    return finish(last_.pipeline_refusal == Pipelines::Refusal::kCompiling ? DrawResult::kCompiling
                                                                           : DrawResult::kPipeline);
  };
  bool made = pipeline != nullptr;
  if (!over && !pipeline) {
    if (!recipe->pipeline) {
      recipe->pipeline = r_.pipelines->look(fixed.state, d.formats, d.topology, *vertex, pixel, d.pass.pass,
                                            &last_.pipeline_refusal, d.samples);
      if (!recipe->pipeline) return not_there();
    }
    pipeline = d.pipeline;
    made = pipeline->made();
    // One that is not made is no hindrance when it has a twin. That is known once the textures are, before step 9.
    if (!made && !(pixel && r_.matched && r_.matched->knows(*pipeline))) {
      if (!need(d, *pipeline, nullptr, call.frame)) return not_there();
      made = true;
    }
  }

  // 6. An empty viewport or scissor is not drawn.
  if (d.empty_viewport) return finish(DrawResult::kEmptyViewport);
  if (d.empty_scissor) return finish(DrawResult::kEmptyScissor);

  // 7. The textures, the vertex fetch constants and the constants.
  const uint32_t used = vertex->info.texture_mask | (pixel ? pixel->info.texture_mask : 0);
  last_.used_textures = used;
  const uint32_t used_samplers = vertex->info.sampler_mask | (pixel ? pixel->info.sampler_mask : 0);
  textures_.set_lod_bias(r_.targets->full() ? 0.0f : lod_bias_);
  textures_.look(used, used_samplers, fetch, call.frame);
  if (textures_.mixed() && r_.given) {
    break_pass(cmd);
    for (uint32_t left = textures_.mixed(); left; left &= left - 1) {
      if (ResolvedTexture* const t = r_.views->find(fetch[std::countr_zero(left)])) r_.given->settle(cmd, *t);
    }
    textures_.look(used, used_samplers, fetch, call.frame);
  }
  if (ranges_of_.vertex != vertex_analysis || (stale_.fetch & d.vertex_constants) ||
      ranges_of_.allow_invalid != options_.allow_invalid_fetch) {
    ranges_of_ = RangesOf();
    ranges_of_.vertex = vertex_analysis;
    ranges_of_.allow_invalid = options_.allow_invalid_fetch;
    vertex_ranges(*vertex_analysis, fetch, options_.allow_invalid_fetch, ranges_);
    stale_.fetch = 0;
  } else if (finder_) {
    VertexRanges anew;
    vertex_ranges(*vertex_analysis, fetch, options_.allow_invalid_fetch, anew);
    if (anew.dropped != ranges_.dropped || anew.ranges != ranges_.ranges) {
      ++broken_kept_;
      backend::log(1, "a draw (vertex shader %016llX) was given vertices that are not its own",
                   (unsigned long long)call.vertex_hash);
    }
  }
  if (ranges_.dropped) return finish(DrawResult::kInvalidFetch);
  hook_info.ranges = &ranges_.ranges;
  // D140: the resolved textures these ranges read are marked. D155: when this draw is the first to mark one, nothing
  // is recorded yet; the caller writes its newest resolve and draws again (then it is marked already).
  if (r_.vertex_resolves && r_.resolved &&
      (ranges_of_.noted_at != r_.resolved->generation() || ranges_of_.noted_frame != r_.resolved->frame())) {
    ranges_of_.noted_at = r_.resolved->generation();
    ranges_of_.noted_frame = r_.resolved->frame();
    r_.vertex_resolves->note_ranges(*r_.resolved, ranges_.ranges,
                                    options_.first_vertex_resolves ? &last_.first_vertex : nullptr);
    if (!last_.first_vertex.empty()) return finish(DrawResult::kVertexResolveFirst);
  }

  // A hook, or the DrawOver, may change the constants.
  const bool changes = (calls & kHookConstants) || (over && over->constants);
  if (changes && calls) classify();
  if (!write_constants(call, d, over, used, changes && !over ? &hook_info : nullptr)) {
    return finish(DrawResult::kConstantsFull);
  }
  // D197 (task T-0223): after the system constants, as NativeXRenderer's ApplyOutdoorLight runs for each stage with
  // float constants after FillSystemConstants and their upload: the cascades this draw tells are for the draws after
  // it. (After the write, so that a draw recorded again for a full ring draws with the same numbers.) Then the shadow
  // map noted when the pixel shader binds its fetch constant 0 (NoteShadowMap, at the texture bindings). The cascades
  // are the ones the shader gets: turned with the shadows when a hook turns those (D218).
  const uint64_t maps_noted = soft_shadows_.stats().noted;
  if (!over) {
    const auto light_stage = [&](uint32_t s, const bf_shaders::ShaderAnalysis& analysis) {
      if (!d.light[s]) return;
      if (!packed_[s]) {
        soft_shadows_.listed(*d.light[s], s, last_registers_[s], analysis.float_bitmap, call.frame);
        return;
      }
      over_floats_[s].resize(256 * 4);
      const uint32_t* packed = floats_[s].data();
      for (uint32_t block = 0; block < 4; ++block) {
        for (uint64_t left = analysis.float_bitmap[block]; left; left &= left - 1) {
          const uint32_t reg = 64 * block + uint32_t(std::countr_zero(left));
          std::memcpy(over_floats_[s].data() + 4 * size_t(reg), packed, 16);
          packed += 4;
        }
      }
      soft_shadows_.listed(*d.light[s], s, over_floats_[s].data(), analysis.float_bitmap, call.frame);
    };
    if (vertex_analysis->float_count) {
      soft_shadows_.vertex_stage();
      light_stage(0, *vertex_analysis);
    }
    if (pixel_analysis && pixel_analysis->float_count) light_stage(1, *pixel_analysis);
    if (pixel && (pixel->info.texture_mask & 1)) soft_shadows_.bound(1, 0, call.frame);
  }

  // 8. Outside the render pass: the texture loads, then the guest data and the converted indices, as the SDK orders
  // them (the textures before the vertex data).
  bool uploads_ok = true;
  if (textures_.loads()) {
    break_pass(cmd);
    stats_.failed_texture_loads += textures_.load(cmd, r_.memory);
    ++stats_.texture_updates;
  }
  std::vector<resources::Range>& parts = parts_;
  parts.clear();
  late_.clear();
  const bool in_front = r_.geometry->has_front();
  std::vector<resources::Range>* const late = in_front ? &late_ : nullptr;
  const resources::Range index_range = Geometry::index_range(host);
  if (options_.buffer_coherence && r_.announce) {
    for (const VertexRange& range : ranges_.ranges) {
      r_.announce->announce(range.start, range.length, resources::Source::kOther);
    }
    if (index_range.end > index_range.begin) {
      r_.announce->announce(index_range.begin, index_range.end - index_range.begin, resources::Source::kOther);
    }
  }
  // The vertices of this draw alone are always new, and nothing has to be asked for them.
  const DrawCall::OwnVertices& own = call.own_vertices;
  if (own.serial && own.serial != own_uploaded_) {
    own_uploaded_ = own.serial;
    bool ok = true;
    ++stats_.guest_copies;
    const bool used = r_.uploads->use_own(own.begin, (own.end + Geometry::kOwnStep - 1) & ~(Geometry::kOwnStep - 1));
    if (used || !in_front || !r_.geometry->upload_own_in_front(own.begin, own.end, r_.memory.data, &ok)) {
      stats_.late_copies += used;
      break_pass(cmd);
      late_.push_back({own.begin, own.end});
      r_.geometry->upload_parts(cmd, late_, r_.memory.data, &ok);
      late_.clear();
    }
    if (!ok) own_uploaded_ = 0;
    uploads_ok &= ok;
  }
  // With nothing announced since the draw before took the same ranges, all of them is there.
  if (ranges_of_.uploaded_at != r_.uploads->dirty().now()) {
    ranges_of_.uploaded_at = r_.uploads->dirty().now();
    for (const VertexRange& range : ranges_.ranges) {
      if (own.serial && range.start >= own.begin && range.start + range.length <= own.end) continue;
      r_.geometry->take_guest(*r_.uploads, range.start, range.start + range.length, parts, late);
    }
  }
  if (index_range.end > index_range.begin) {
    r_.geometry->take_guest(*r_.uploads, index_range.begin, index_range.end, parts, late);
  }
  if (r_.vertex_resolves && r_.resolved) {
    if (!parts.empty()) r_.vertex_resolves->keep_written(*r_.resolved, parts);
    if (!late_.empty()) r_.vertex_resolves->keep_written(*r_.resolved, late_);
  }
  // In front of all this submit's draws when none of them uses what is copied; else here, outside the render pass.
  if (!parts.empty()) {
    bool ok = true;
    stats_.guest_copies += parts.size();
    if (!in_front || !r_.geometry->upload_in_front(parts, r_.memory.data, &ok)) {
      break_pass(cmd);
      r_.geometry->upload_parts(cmd, parts, r_.memory.data, &ok);
    }
    uploads_ok &= ok;
  }
  if (!late_.empty()) {
    bool ok = true;
    stats_.guest_copies += late_.size();
    stats_.late_copies += late_.size();
    break_pass(cmd);
    r_.geometry->upload_parts(cmd, late_, r_.memory.data, &ok);
    uploads_ok &= ok;
  }
  if (r_.geometry->converted_pending(*r_.primitives)) {
    bool ok = true;
    if (!in_front || !r_.geometry->upload_converted_in_front(*r_.primitives, &ok)) {
      break_pass(cmd);
      r_.geometry->upload_converted(cmd, *r_.primitives, &ok);
    }
    uploads_ok &= ok;
    ++stats_.converted_copies;
  }

  // Sets 2 and 3: their views may be resolved textures, whose barriers go outside the pass too. The sets are made with
  // the layouts of the two shaders, which an over pipeline has too.
  const Pipelines::Layout* layout =
      pipeline ? pipeline->layout : r_.pipelines->layout(vertex->info, pixel ? &pixel->info : nullptr);
  if (!layout) return finish(DrawResult::kPipeline);
  const Pipelines::Shader* stages[2] = {vertex, pixel};
  const bool has_set[2] = {layout->textures_vertex + layout->samplers_vertex != 0,
                           layout->textures_pixel + layout->samplers_pixel != 0};
  const DrawTextures::Set* held[2] = {};
  VkDescriptorSet texture_sets[2] = {};
  for (uint32_t s = 0; s < 2; ++s) {
    if (!stages[s] || !has_set[s]) continue;
    DrawTextures::Missing missing;
    held[s] = textures_.set(s, stages[s]->info, layout->sets[kSetTexturesVertex + s], missing);
    if (!held[s]) {
      return finish(missing == DrawTextures::Missing::kObjects ? DrawResult::kTextureObjects : DrawResult::kTextureSet);
    }
    recorded_.textures[s] = held[s]->given;
    texture_sets[s] = held[s]->given.set;
  }
  if (soft_shadows_.stats().noted != maps_noted && held[1]) note_shadow_view(*pixel, *held[1], fetch, call.frame);
  // The shader that knows these textures and this state. It may be there before the pipeline itself.
  const MatchedPipelines::Match* twin = nullptr;
  VkPipeline drawn_with = VK_NULL_HANDLE;
  if (!over && pixel && r_.matched && r_.matched->on()) {
    const uint32_t facts = held[1] ? held[1]->facts : 0;
    twin = match(d, recipe->twin, *pipeline, held[1]);
    if (twin) drawn_with = twin->now();
    if (finder_) check_facts(call, facts, pixel->info.texture_mask, twin);
  }
  // A pass with more targets, when what draws there is as good as what the draw has for its own.
  const Targets::Pass* pass = &d.pass;
  Target* const* targets = d.targets;
  if (!over && !last_.chosen && wider(d)) {
    if (const Pipelines::Pipeline* const wide = wide_pipeline(*recipe)) {
      const MatchedPipelines::Match* its = nullptr;
      if (pixel && r_.matched && r_.matched->on()) {
        its = match(d, recipe->wide_twin, *wide, held[1]);
      }
      const VkPipeline with = its ? its->now() : VK_NULL_HANDLE;
      if (with || (wide->made() && !(its && its->asked.load(std::memory_order_acquire)))) {
        pipeline = wide;
        twin = its;
        drawn_with = with;
        made = wide->made();
        pass = &wide_pass_;
        targets = wide_targets_;
        ++stats_.wide;
      }
    }
  }
  if (!over && !made && !drawn_with) {
    made = need(d, *pipeline, twin, call.frame) != nullptr;
    if (!made && twin) drawn_with = twin->pipeline.load(std::memory_order_acquire);
    if (!made && !drawn_with) return not_there();
  }
  Barriers together(*r_.device, cmd);
  for (const DrawTextures::Set* set : held) {
    for (uint32_t i = 0; set && i < set->sampled_count; ++i) {
      const TextureViews::Viewed& v = set->sampled[i];
      bool there = false;  // both stages may sample one
      for (uint32_t n = 0; n < recorded_.sampled_count; ++n) {
        there |= recorded_.sampled[n].texture == v.texture && recorded_.sampled[n].packed == v.packed;
      }
      if (!there && recorded_.sampled_count < 6) recorded_.sampled[recorded_.sampled_count++] = {v.texture, v.packed};
      if (!resolved_sample_needs_barrier(*v.texture, v.packed)) continue;
      break_pass(cmd);
      resolved_use(cmd, *r_.device, *v.texture, v.packed, TargetUse::kSampled, &together);
      ++stats_.resolved_barriers;
    }
  }
  if (r_.geometry->pending()) {
    break_pass(cmd);
    r_.geometry->before_draws(cmd);
  }
  IndexBinding& index = last_.index;
  if (!r_.geometry->index_binding(host, index, &last_.index_problem)) return finish(DrawResult::kIndices);

  // What `recorded` gives that `last_` does not hold (take_recipe gives the rest).
  for (uint32_t i = 0; i < 4; ++i) recorded_.blend[i] = as_float(state.blend.factor.value[i]);
  recorded_.initiator = initiator;
  recorded_.pixel_hash = call.pixel_hash;
  recorded_.first_vertex_address = ranges_.ranges.empty() ? 0 : ranges_.ranges[0].start;
  recorded_.indices = index_range;

  if (over) {
    together.record();
    RecordedDraw again;
    fill_recorded(again);
    const DrawResult result = issue_over(cmd, again, *over);
    return finish(result == DrawResult::kDrawn && !uploads_ok ? DrawResult::kUploads : result);
  }

  // Task T-0226: the features' hooks, after every check that can refuse the draw and before its commands. They may
  // move the host viewport, cut the host scissor and put other views into the texture sets' objects; a stage whose
  // views changed gets its set again. Without a hook nothing here runs.
  uint32_t more = 0;
  if (calls & (kHookBefore | kHookAfter)) {
    last_.hooked = true;
    ++stats_.hooked;
    classify();
  }
  bool edited = false;
  if (calls & kHookBefore) {
    for (Hook& h : hooks_) {
      h.edits = (h.calls & kHookBefore) && h.hook->edits(hook_info);
      edited |= h.edits;
    }
  }
  if (edited) {
    together.record();  // a hook may record commands of its own
    DrawEdit& edit = edit_;
    edit = DrawEdit();
    edit.scissor = last_.host_scissor;
    edit.viewport = last_.host_viewport;
    for (uint32_t s = 0; s < 2; ++s) {
      if (!held[s]) continue;
      DrawTextures::objects(*held[s], objects_[s]);
      edit.objects[s] = &objects_[s];
      views_before_[s] = objects_[s].views;
    }
    for (const Hook& h : hooks_) {
      if (h.edits) h.hook->before(hook_info, edit);
    }
    // On the target, as the draw's own scissor (step 6).
    const VkRect2D cut = on_target(edit.scissor);
    if (!same(cut, last_.host_scissor)) {
      last_of_ = nullptr;
      last_.host_scissor = cut;
      last_.scissor_changed = true;
      ++stats_.scissors_changed;
    }
    if (!same(edit.viewport, last_.host_viewport) && drawable(edit.viewport)) {
      last_of_ = nullptr;
      last_.host_viewport = edit.viewport;
      last_.viewport_changed = true;
      ++stats_.viewports_changed;
    }
    for (uint32_t s = 0; s < 2; ++s) {
      if (!edit.objects[s]) continue;
      const std::vector<VkImageView>& before = views_before_[s];
      std::vector<VkImageView>& views = objects_[s].views;
      if (views.size() != before.size()) views = before;  // a list a hook resized is not taken
      uint32_t replaced = 0;
      for (size_t i = 0; i < views.size(); ++i) {
        if (!views[i]) views[i] = before[i];  // no view is not one
        if (views[i] != before[i]) ++replaced;
      }
      if (!replaced) continue;
      last_.views_replaced += replaced;
      stats_.views_replaced += replaced;
      texture_sets[s] = r_.sets->get(layout->sets[kSetTexturesVertex + s], objects_[s], &recorded_.textures[s]);
      if (!texture_sets[s]) {
        ++stats_.hooked_set_failures;
        return told(cmd, hook_info, finish(DrawResult::kTextureSet));
      }
    }
    more = std::min<uint32_t>(edit.more_count, 4);
  }

  // The render pass: kept while its targets stay; else a new one, after the barriers of its targets.
  if (open_.pass != pass->pass || open_.framebuffer != pass->framebuffer) {
    if (open_.by) not_wide_enough(d);
    end_pass(cmd);
    bool noted = false;
    for (uint32_t i = 0; i < 4; ++i) noted |= targets[i] && targets[i]->notes;
    if (noted && r_.given && !begin_colors(cmd, *recipe, !more && !last_.chosen, targets, *pass, fetch, together)) {
      return told(cmd, hook_info, finish(DrawResult::kNoTargets));
    }
    Targets::PassClears clears;
    const bool any = !multisampled && r_.targets->take_clears(targets, *pass, clears);
    for (uint32_t i = 0; i < 5; ++i) {
      Target* const target = targets[i];
      if (!target) continue;
      if (multisampled) {
        r_.targets->use(cmd, *target, target->msaa, TargetUse::kAttachment, &together);
      } else {
        r_.targets->use(cmd, *target, TargetUse::kAttachment, &together);
      }
    }
    together.record();
    begin_pass(cmd, pass->pass, pass->framebuffer, pass->width, pass->height, any ? &clears : nullptr);
    stats_.wide_begun += pass != &d.pass;
    if (!d.twins && !over) {
      open_.by = recipe;
      std::memcpy(open_.targets, targets, sizeof(open_.targets));
      open_.width = pass->width, open_.height = pass->height;
    }
  }

  // 9. The draw.
  Binds b;
  b.pipeline = pipeline;
  b.twin = drawn_with;
  stats_.pixels += pixel != nullptr;
  stats_.matched += drawn_with != VK_NULL_HANDLE;
  stats_.matched_first += !made;
  if (r_.matched && r_.matched->on()) r_.matched->drawn(*pipeline, twin, drawn_with != VK_NULL_HANDLE);
  b.constants = &recorded_.constants;
  b.sets[0] = texture_sets[0];
  b.sets[1] = texture_sets[1];
  b.blend = recorded_.blend;
  b.stencil_reference = fixed.stencil_reference;
  b.state = &fixed.state;
  b.index = &index;
  bind(cmd, b);
  set_area(cmd, last_.host_viewport, last_.host_scissor);
  issue(cmd, index);
  for (uint32_t i = 0; i < more; ++i) {
    if (!drawable(edit_.more[i].viewport)) continue;
    set_area(cmd, edit_.more[i].viewport, on_target(edit_.more[i].scissor));
    issue(cmd, index);
    ++stats_.passes_more;
  }
  recorded_.drawn = true;
  return told(cmd, hook_info, finish(uploads_ok ? DrawResult::kDrawn : DrawResult::kUploads));
}

const MatchedPipelines::Match* HostDraws::match(const Recipe& d, Twin& twin, const Pipelines::Pipeline& pipeline,
                                                const DrawTextures::Set* textures) {
  const SystemConstants& c = *last_.system;
  // A hook that says something else of the textures than the constants do. None does.
  if (&c != &system_ && (c.textures_resolution_scaled != system_.textures_resolution_scaled ||
                         std::memcmp(c.texture_swizzled_signs, system_.texture_swizzled_signs,
                                     sizeof(c.texture_swizzled_signs)) ||
                         std::memcmp(c.texture_swizzles, system_.texture_swizzles, sizeof(c.texture_swizzles)))) {
    return nullptr;
  }
  const uint32_t facts = textures ? textures->facts : 0;
  uint32_t flags = c.flags & bf_shaders::PixelState::kFlags;
  if (const uint32_t asks = pipeline.pixel->asks & options_.draw_facts) {
    static constexpr float kOff[4] = {};
    if (asks & bf_shaders::PixelState::kSmallNumbers && (!textures || textures->small) &&
        small_constants(pixel_large_, pipeline.pixel->reads, last_.pixel_floats)) {
      flags |= bf_shaders::PixelState::kSmallNumbers;
    }
    // By the player's setting, as what earlier runs drew with is made. With soft shadows some draws have none either,
    // those before the first shadow map for example: they take the shaders of the others.
    if (soft_shadows_.mode() == SoftShadowMode::kOff && !std::memcmp(c.soft_shadow[0], kOff, sizeof(kOff))) {
      flags |= asks & bf_shaders::PixelState::kNoSoftShadows;
    }
    stats_.small_asked += (asks & bf_shaders::PixelState::kSmallNumbers) != 0;
    stats_.small += (flags & bf_shaders::PixelState::kSmallNumbers) != 0;
  }
  // One that comes is asked for at each draw: a change of the map may have given back what was drawn with before.
  if (!twin.match || twin.match->comes() || twin.match->general != &pipeline || twin.facts != facts ||
      twin.flags != flags || std::memcmp(twin.bias, c.color_exp_bias, sizeof(twin.bias))) {
    bf_shaders::PixelState state;
    state.flags = flags;
    // Of the targets it draws into. What the registers have for the others means nothing.
    std::memcpy(state.color_exp_bias, c.color_exp_bias, sizeof(uint32_t) * d.fixed.state.color_targets);
    twin.match = r_.matched->find(pipeline, facts, state);
    twin.facts = facts;
    twin.flags = flags;
    std::memcpy(twin.bias, c.color_exp_bias, sizeof(twin.bias));
  }
  return twin.match;
}

void HostDraws::check_facts(const DrawCall& call, uint32_t facts, uint32_t textures,
                            const MatchedPipelines::Match* twin) {
  const TextureFacts::List* const list = r_.matched->facts().list(facts);
  uint32_t copy[32][6];
  const uint32_t* const words = r_.samplers->sent_fetch(fetch_words(*call.state), last_.used_textures, copy);
  const uint32_t known = twin ? twin->state.flags : 0;
  bool holds = true;
  if (known & bf_shaders::PixelState::kSmallNumbers) {
    const float* const values = last_.pixel_floats ? last_values(1) : nullptr;
    const std::vector<uint8_t>& reads = twin->general->pixel->reads;
    for (uint32_t i = 0; i < 4 * last_.pixel_floats; ++i) {
      if (!(reads[i / 4] >> i % 4 & 1)) continue;
      holds &= std::fabs(values[i]) < float(1 << bf_shaders::kSmallConstant);
    }
    for (uint32_t left = textures; left; left &= left - 1) {
      const uint32_t(&one)[6] = fetch_words(*call.state)[std::countr_zero(left)];
      holds &= bf_shaders::IsSmallTexture(one[1], one[3]);
    }
  }
  if (known & bf_shaders::PixelState::kNoSoftShadows) {
    for (const float value : last_.system->soft_shadow[0]) holds &= value == 0;
  }
  if (!holds && ++broken_kept_ <= 20) {
    backend::log(1, "a draw (shaders %016llX %016llX) was given a shader for small numbers, or for no soft shadows",
                 (unsigned long long)call.vertex_hash, (unsigned long long)call.pixel_hash);
  }
  if (!facts) return;
  bool right = list && list->textures == textures;
  size_t at = 0;
  for (uint32_t left = right ? textures : 0; left; left &= left - 1) {
    const uint32_t i = uint32_t(std::countr_zero(left));
    right = right && list->facts[at++] == bf_shaders::MakeTextureFact(
                                              system_.texture_swizzles[i >> 1] >> 12 * (i & 1),
                                              system_.texture_swizzled_signs[i >> 2] >> 8 * (i & 3),
                                              words[6 * size_t(i) + 3], words[6 * size_t(i) + 4],
                                              system_.textures_resolution_scaled >> i & 1);
  }
  if (right || ++broken_kept_ > 20) return;
  backend::log(1, "a draw (shaders %016llX %016llX) was given a shader for other textures than its own",
               (unsigned long long)call.vertex_hash, (unsigned long long)call.pixel_hash);
}

bool HostDraws::write_constants(const DrawCall& call, const Recipe& d, const DrawOver* over, uint32_t textures,
                                const DrawHookInfo* hooks) {
  const bf::device::State& state = *call.state;
  const uint32_t(&fetch)[32][6] = fetch_words(state);
  const bf_shaders::ShaderAnalysis* const analyses[2] = {d.vertex_analysis, d.pixel_analysis};
  last_registers_[0] = state.sent.constants.data();
  last_registers_[1] = state.sent.constants.data() + 4 * bf::device::kShaderConstants;
  last_.vertex_floats = d.float_count[0];
  last_.pixel_floats = d.float_count[1];

  // The system constants, each part only when something of it changed.
  if (stale_.system_lines & kSystemLines) {
    const uint32_t few[8] = {state.blend.alpha_reference.value, state.geometry.restart_index.value,
                             state.geometry.maximum_index.value, state.geometry.minimum_index.value,
                             state.tessellation.maximum.value, state.tessellation.minimum.value,
                             state.raster.point_size.value, state.raster.point_limits.value};
    if (std::memcmp(few, sent_.few, sizeof(few))) {
      std::memcpy(sent_.few, few, sizeof(few));
      sent_.recipe = nullptr;
    }
  }
  stale_.system_lines = 0;
  SystemOptions& options = options_.system;
  const RenderScale& scale = r_.targets->picture_scale();
  options.texture_scale[0] = std::max(scale.x, 1.0f), options.texture_scale[1] = std::max(scale.y, 1.0f);
  if (sent_.cascades != soft_shadows_.changes() || sent_.guest_color_range != options.guest_color_range ||
      sent_.soft_shadow_alpha_tested != options.soft_shadow_alpha_tested ||
      std::memcmp(sent_.texture_scale, options.texture_scale, sizeof(sent_.texture_scale))) {
    std::memcpy(options.soft_shadow, soft_shadows_.values(), sizeof(options.soft_shadow));
    sent_.cascades = soft_shadows_.changes();
    sent_.guest_color_range = options.guest_color_range;
    std::memcpy(sent_.texture_scale, options.texture_scale, sizeof(sent_.texture_scale));
    sent_.soft_shadow_alpha_tested = options.soft_shadow_alpha_tested;
    sent_.recipe = nullptr;
  }
  bool textures_changed = false;
  const TextureConstants& texture_constants = textures_.constants(options.resolution_scaled, textures_changed);
  // Not the state part of a kept recipe: a draw over another's, the area of a widened partition, a state a hook chose.
  const bool own_state = &d == &own_ || last_of_ != &d;
  if (own_state || sent_.recipe != &d) {
    SystemConstants before;
    if (sent_.system) before = system_;
    fill_system(call, d, texture_constants, system_);
    sent_.system = sent_.system && !std::memcmp(&before, &system_, sizeof(system_));
    sent_.recipe = own_state ? nullptr : &d;
  } else {
    SystemRegisters regs;
    regs.draw_initiator = call.part.draw.initiator;
    regs.index_offset = call.part.index_offset;
    regs.reset_index = sent_.few[1];
    bool changed = fill_system_indices(regs, last_.primitives, system_);
    if (textures_changed) changed |= fill_system_textures(texture_constants, options, system_);
    sent_.system &= !changed;
  }
  last_.system = &system_;

  // A hook, or the DrawOver, changes the packed floats in place, and the system constants in a copy, since the member
  // is kept from draw to draw.
  bool own_system = false;
  packed_[0] = packed_[1] = false;
  for (uint32_t s = 0; s < 2 && (hooks || (over && over->constants)); ++s) {
    if (!d.float_count[s]) continue;
    DrawConstants c;
    c.hash = s ? call.pixel_hash : call.vertex_hash;
    bool wanted = !hooks;
    for (const Hook& h : hooks_) {
      wanted |= hooks && (h.calls & kHookConstants) && h.hook->changes_constants(*hooks, s, c.hash);
    }
    if (!wanted) continue;
    packed_[s] = true;
    pack_float_constants(*analyses[s], last_registers_[s], floats_[s].data());
    c.call = &call;
    c.stage = s;
    c.analysis = analyses[s];
    c.registers = reinterpret_cast<const float*>(last_registers_[s]);
    c.values = reinterpret_cast<float*>(floats_[s].data());
    c.count = d.float_count[s];
    c.system = SystemEdit(&edited_, &system_, &own_system);
    if (over) {
      over->constants(over->context, c);
      continue;
    }
    for (const Hook& h : hooks_) {
      if ((h.calls & kHookConstants) && h.hook->changes_constants(*hooks, s, c.hash)) h.hook->constants(*hooks, c);
    }
  }
  if (d.particle_light && options_.particle_light_by_time && d.float_count[1]) {
    if (!packed_[1]) pack_float_constants(*analyses[1], last_registers_[1], floats_[1].data());
    const float kept = particle_light_.kept(r_.targets->frame(), ParticleLight::Clock::now());
    packed_[1] |= ParticleLight::put(*analyses[1], kept, floats_[1].data());
  }
  own_system = own_system && std::memcmp(&edited_, &system_, sizeof(system_));
  if (own_system) last_.system = &edited_;

  // The pieces to write: those of which something the shaders read changed since the last one was written.
  ConstantBuffers& ring = *r_.constants;
  uint32_t bytes[kConstantsBindings] = {};
  uint32_t read = 1u << kConstantsSystem | 1u << kConstantsBoolLoop | 1u << kConstantsFetch;
  if (own_system || !sent_.system || !ring.held(kConstantsSystem)) bytes[kConstantsSystem] = sizeof(SystemConstants);
  for (uint32_t s = 0; s < 2; ++s) {
    if (!d.float_count[s]) continue;
    const uint32_t binding = kConstantsFloatVertex + s;
    read |= 1u << binding;
    const bf_shaders::ShaderAnalysis* const of = sent_.floats[s];
    const bool keeps = !packed_[s] && of && ring.held(binding) && !(stale_.floats[s] & d.float_groups[s]) &&
                       (of == analyses[s] || alike(of->float_bitmap, analyses[s]->float_bitmap));
    if (!keeps) bytes[binding] = 16 * d.float_count[s];
  }
  static_assert(sizeof(state.sent.bool_loop) == 4 * kBoolLoopWords && sizeof(state.sent.fetch) == 4 * kFetchWords);
  if (stale_.bool_loop || !ring.held(kConstantsBoolLoop)) bytes[kConstantsBoolLoop] = 4 * kBoolLoopWords;
  if (sent_.forced != r_.samplers->changes_fetch()) {
    sent_.forced = !sent_.forced;
    sent_.sampled = sent_.fetched = 0;
  }
  if ((textures & ~sent_.sampled) || (d.vertex_constants & ~sent_.fetched) || !ring.held(kConstantsFetch)) {
    bytes[kConstantsFetch] = 4 * kFetchWords;
  }
  if (over && over->previous_values) {
    read |= 1u << kConstantsPrevious;
    bytes[kConstantsPrevious] = 16 * d.float_count[0];
  }

  uint8_t* to[kConstantsBindings] = {};
  if (!ring.place(bytes, to)) return false;
  if (bytes[kConstantsSystem]) {
    std::memcpy(to[kConstantsSystem], last_.system, sizeof(SystemConstants));
    sent_.system = !own_system;
  }
  for (uint32_t s = 0; s < 2; ++s) {
    const uint32_t binding = kConstantsFloatVertex + s;
    if (!bytes[binding]) continue;
    if (packed_[s]) {
      std::memcpy(to[binding], floats_[s].data(), bytes[binding]);
      if (s) large_constants(floats_[s].data(), d.float_count[s], pixel_large_);
    } else {
      pack_float_constants(*analyses[s], last_registers_[s], reinterpret_cast<uint32_t*>(to[binding]),
                           s ? pixel_large_ : nullptr);
    }
    sent_.floats[s] = packed_[s] ? nullptr : analyses[s];
    stale_.floats[s] = 0;
  }
  if (bytes[kConstantsBoolLoop]) {
    std::memcpy(to[kConstantsBoolLoop], state.sent.bool_loop.data(), 4 * kBoolLoopWords);
    stale_.bool_loop = false;
  }
  if (bytes[kConstantsFetch]) {
    r_.samplers->send_fetch(fetch, textures, reinterpret_cast<uint32_t(*)[6]>(to[kConstantsFetch]), sent_.sampled,
                            sent_.fetched);
  }
  if (bytes[kConstantsPrevious]) {
    std::memcpy(to[kConstantsPrevious], over->previous_values, bytes[kConstantsPrevious]);
  }
  ring.bind(read, recorded_.constants);
  if (finder_) check_constants(call, d, textures, !own_system);
  return true;
}

void HostDraws::fill_system(const DrawCall& call, const Recipe& d, const TextureConstants& textures,
                            SystemConstants& c) const {
  SystemDraw draw;
  draw.primitives = &last_.primitives;
  draw.viewport = &last_.viewport;
  draw.polygonal = d.raster.polygonal;
  draw.alpha_to_coverage_blended = d.alpha_blended;
  draw.depth_write = last_.fixed.state.depth_test && last_.fixed.state.depth_write;
  if (d.sized) draw.pixel_scale[0] = d.sized->scale.x, draw.pixel_scale[1] = d.sized->scale.y;
  fill_system_constants(system_registers(*call.state, call.part.draw.initiator, call.part.index_offset), draw, textures,
                        options_.system, c);
}

void HostDraws::check_constants(const DrawCall& call, const Recipe& d, uint32_t textures, bool system) {
  const bf::device::State& state = *call.state;
  const uint32_t(&fetch)[32][6] = fetch_words(state);
  const auto broken = [&](const char* part) {
    if (++broken_kept_ > 20) return;
    backend::log(1, "a draw (shaders %016llX %016llX) was given constants that are not its own: %s",
                 (unsigned long long)call.vertex_hash, (unsigned long long)call.pixel_hash, part);
  };
  bool changed = false;
  std::memcpy(options_.system.soft_shadow, soft_shadows_.values(), sizeof(options_.system.soft_shadow));
  fill_system(call, d, textures_.constants(options_.system.resolution_scaled, changed), checked_);
  if (!alike(checked_, system_)) broken("the system constants kept");
  if (system && std::memcmp(r_.constants->written(kConstantsSystem), &checked_, sizeof(checked_))) {
    broken("the system constants");
  }
  const bf_shaders::ShaderAnalysis* const analyses[2] = {d.vertex_analysis, d.pixel_analysis};
  for (uint32_t s = 0; s < 2; ++s) {
    if (!d.float_count[s] || packed_[s]) continue;
    uint32_t floats[256 * 4];
    const uint32_t count = pack_float_constants(*analyses[s], last_registers_[s], floats);
    if (count != d.float_count[s] ||
        std::memcmp(r_.constants->written(kConstantsFloatVertex + s), floats, 16 * size_t(count))) {
      broken(s ? "the pixel shader's floats" : "the vertex shader's floats");
    }
  }
  if (std::memcmp(r_.constants->written(kConstantsBoolLoop), state.sent.bool_loop.data(), 4 * kBoolLoopWords)) {
    broken("the bool and loop constants");
  }
  uint32_t copy[32][6], sent[32][6];
  const uint32_t* const want = r_.samplers->sent_fetch(fetch, textures, copy);
  std::memcpy(sent, r_.constants->written(kConstantsFetch), sizeof(sent));
  for (uint32_t left = textures | d.vertex_constants; left; left &= left - 1) {
    const uint32_t i = uint32_t(std::countr_zero(left));
    if (std::memcmp(sent[i], want + 6 * size_t(i), sizeof(sent[i]))) {
      broken("the fetch constants");
      break;
    }
  }
}

const float* HostDraws::last_values(uint32_t stage) const {
  const uint32_t s = stage ? 1 : 0;
  const bf_shaders::ShaderAnalysis* const analysis = s ? last_.pixel_analysis : last_.vertex_analysis;
  if (!packed_[s] && analysis && last_registers_[s]) {
    pack_float_constants(*analysis, last_registers_[s], floats_[s].data());
    packed_[s] = true;
  }
  return reinterpret_cast<const float*>(floats_[s].data());
}

void HostDraws::note_shadow_view(const Pipelines::Shader& pixel, const DrawTextures::Set& set,
                                 const uint32_t (&fetch)[32][6], uint64_t frame) {
  for (uint32_t i = 0; i < pixel.info.textures.size() && i < set.view_count; ++i) {
    if (pixel.info.textures[i].fetch_constant != 0) continue;
    shadow_view_.view = set.views[i];
    const bool resolved = set.kinds[i] == ViewKind::kResolved;
    shadow_view_.packed = resolved && r_.views->reads_packed(fetch[0]);
    shadow_view_.texture = resolved ? r_.views->find(fetch[0]) : nullptr;
    shadow_view_.frame = frame;
    return;
  }
}

}  // namespace bf::render::draw
