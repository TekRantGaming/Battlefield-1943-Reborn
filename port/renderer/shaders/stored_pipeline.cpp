// See stored_pipeline.h. DiligentCore's numbers were read in its GraphicsTypes.h, BlendState.h, DepthStencilState.h and
// RasterizerState.h of Reborn 0.4.8.12, and what NativeXRenderer makes of them in its pipelines.cpp and DiligentCore's
// VulkanTypeConversions.cpp. test/compare_stored_pipeline.cpp holds this file against the latter.
#include "stored_pipeline.h"

#include <cstring>
#include <string>
#include <unordered_set>

#include "modification.h"

namespace bf_shaders {

namespace {

using bf::render::draw::BlendTarget;
using bf::render::draw::FixedState;
using bf::render::draw::StencilFace;

struct Pair {
  uint32_t file, vulkan;
};

// The formats NativeXRenderer's and our targets have. The file's numbers are DiligentCore's TEXTURE_FORMAT.
constexpr Pair kFormats[] = {
    {0, 0},     // none
    {10, 97},   // R16G16B16A16_SFLOAT
    {16, 103},  // R32G32_SFLOAT
    {20, 130},  // D32_SFLOAT_S8_UINT
    {28, 37},   // R8G8B8A8_UNORM
    {34, 83},   // R16G16_SFLOAT
    {40, 126},  // D32_SFLOAT: only the map of what keeps rain and snow off (weather/game/scene_masks.h BlockerMap)
    {41, 100},  // R32_SFLOAT
    {45, 129},  // D24_UNORM_S8_UINT
    {61, 9},    // R8_UNORM: the same map
};
constexpr uint32_t kD32 = 130, kD24 = 129, kD32Alone = 126;
constexpr bool IsDepth(uint32_t format) { return format == kD24 || format == kD32 || format == kD32Alone; }

constexpr Pair kTopologies[] = {
    {1, 3},  // triangle list
    {2, 4},  // triangle strip
    {3, 0},  // point list
    {4, 1},  // line list
    {5, 2},  // line strip
};

// BLEND_FACTOR and VkBlendFactor. The file knows no constant alpha: NativeXRenderer draws the console's constant alpha
// with the constant color's factor in the alpha equation, where it means the same.
constexpr Pair kFactors[] = {
    {1, 0},    // zero
    {2, 1},    // one
    {3, 2},    // source color
    {4, 3},    // 1 - source color
    {5, 6},    // source alpha
    {6, 7},    // 1 - source alpha
    {7, 8},    // destination alpha
    {8, 9},    // 1 - destination alpha
    {9, 4},    // destination color
    {10, 5},   // 1 - destination color
    {11, 14},  // source alpha saturated
    {12, 10},  // constant color
    {13, 11},  // 1 - constant color
};

template <size_t N>
bool ToVulkan(const Pair (&table)[N], uint32_t file, uint32_t& vulkan) {
  for (const Pair& p : table) {
    if (p.file == file) return vulkan = p.vulkan, true;
  }
  return false;
}
template <size_t N>
bool ToFile(const Pair (&table)[N], uint32_t vulkan, uint32_t& file) {
  for (const Pair& p : table) {
    if (p.vulkan == vulkan) return file = p.file, true;
  }
  return false;
}

// Comparisons, stencil and blend operations: the same order in both, and the file begins at 1.
constexpr uint32_t kCompares = 8, kStencilOps = 8, kBlendOps = 5;
constexpr uint8_t kAlways = 7;
bool FromOne(uint8_t file, uint32_t count, uint8_t& vulkan) {
  if (file < 1 || file > count) return false;
  vulkan = uint8_t(file - 1);
  return true;
}

constexpr StencilFace kNoStencil = {0, 0, 0, kAlways};             // keep, keep, keep, always
constexpr BlendTarget kNoBlend = {0, 1, 0, 0, 1, 0, 0, 0};         // one, zero, add, for color and alpha

bool Face(const uint8_t (&file)[4], StencilFace& out) {  // the file: fail, depth fail, pass, compare
  return FromOne(file[0], kStencilOps, out.fail) && FromOne(file[1], kStencilOps, out.depth_fail) &&
         FromOne(file[2], kStencilOps, out.pass) && FromOne(file[3], kCompares, out.compare);
}
void Face(const StencilFace& face, uint8_t (&file)[4]) {
  file[0] = uint8_t(face.fail + 1), file[1] = uint8_t(face.depth_fail + 1);
  file[2] = uint8_t(face.pass + 1), file[3] = uint8_t(face.compare + 1);
}

bool Blend(const StoredPipelineState::Target& file, BlendTarget& out) {
  out = kNoBlend;
  out.write_mask = file.write_mask;
  if (file.write_mask > 0xF) return false;
  if (!file.blend_enable) return true;
  uint32_t src, dst, src_alpha, dst_alpha;
  if (!ToVulkan(kFactors, file.src, src) || !ToVulkan(kFactors, file.dst, dst) ||
      !ToVulkan(kFactors, file.src_alpha, src_alpha) || !ToVulkan(kFactors, file.dst_alpha, dst_alpha) ||
      !FromOne(file.op, kBlendOps, out.op) || !FromOne(file.op_alpha, kBlendOps, out.op_alpha)) {
    return false;
  }
  out.enable = 1;
  out.src = uint8_t(src), out.dst = uint8_t(dst);
  out.src_alpha = uint8_t(src_alpha), out.dst_alpha = uint8_t(dst_alpha);
  return true;
}
bool Blend(const BlendTarget& target, StoredPipelineState::Target& file) {
  file = {};
  file.write_mask = target.write_mask;
  if (!target.enable) return true;
  uint32_t src, dst, src_alpha, dst_alpha;
  if (!ToFile(kFactors, target.src, src) || !ToFile(kFactors, target.dst, dst) ||
      !ToFile(kFactors, target.src_alpha, src_alpha) || !ToFile(kFactors, target.dst_alpha, dst_alpha)) {
    return false;
  }
  file.blend_enable = 1;
  file.src = uint8_t(src), file.dst = uint8_t(dst), file.op = uint8_t(target.op + 1);
  file.src_alpha = uint8_t(src_alpha), file.dst_alpha = uint8_t(dst_alpha), file.op_alpha = uint8_t(target.op_alpha + 1);
  return true;
}

}  // namespace

Stored FromStored(const StoredPipeline& stored, DrawPipeline& out) {
  const StoredPipelineState& in = stored.state;
  const bool motion = stored.pixel_hash == kStoredMotionPixelHash;
  out = DrawPipeline();
  out.vertex = {0, stored.vertex_hash, stored.vertex_modification};
  if (!motion && stored.pixel_hash) out.pixel = {1, stored.pixel_hash, stored.pixel_modification};
  out.samples = in.samples;
  if (!ToVulkan(kTopologies, in.topology, out.topology)) return Stored::kUnknown;
  uint32_t last = 0;
  for (uint32_t i = 0; i < 4; ++i) {
    if (!ToVulkan(kFormats, in.color_formats[i], out.formats[i])) return Stored::kUnknown;
    if (IsDepth(out.formats[i])) return Stored::kUnknown;
    if (out.formats[i]) last = i + 1;
  }
  if (!ToVulkan(kFormats, in.depth_format, out.formats[4])) return Stored::kUnknown;
  const bool depth = out.formats[4] != 0;
  if (depth && !IsDepth(out.formats[4])) return Stored::kUnknown;
  if (last != in.color_count) return Stored::kUnknown;

  FixedState& state = out.state;
  std::memset(&state, 0, sizeof(state));
  state.color_targets = in.color_count;
  state.depth_target = depth;
  if (in.cull_mode < 1 || in.cull_mode > 3) return Stored::kUnknown;
  state.cull_mode = uint8_t(in.cull_mode - 1);             // none, front, back
  state.front_face = in.front_counter_clockwise ? 0 : 1;   // counterclockwise 0, clockwise 1
  state.polygon_mode = in.wireframe ? 1 : 0;               // fill 0, line 1
  state.depth_clamp = in.depth_clip ? 0 : 1;
  state.depth_test = in.depth_enable ? 1 : 0;
  state.depth_write = in.depth_write ? 1 : 0;
  if (!FromOne(in.depth_compare, kCompares, state.depth_compare)) return Stored::kUnknown;
  state.front = state.back = kNoStencil;
  if (in.stencil_enable) {
    state.stencil_test = 1;
    if (!Face(in.stencil_front, state.front) || !Face(in.stencil_back, state.back)) return Stored::kUnknown;
    state.stencil_compare_mask = in.stencil_read_mask;
    state.stencil_write_mask = in.stencil_write_mask;
  }
  state.depth_bias_constant = in.depth_bias;
  state.depth_bias_slope = in.depth_bias_slope;
  for (uint32_t i = 0; i < in.color_count; ++i) {
    if (!Blend(in.targets[i], state.targets[i])) return Stored::kUnknown;
  }
  return motion ? Stored::kMotion : Stored::kDraw;
}

bool ToStored(const DrawPipeline& pipeline, StoredPipeline& out, bool motion) {
  const FixedState& state = pipeline.state;
  std::memset(&out, 0, sizeof(out));
  out.vertex_hash = pipeline.vertex.hash;
  out.vertex_modification = pipeline.vertex.modification;
  if (motion) {
    out.pixel_hash = kStoredMotionPixelHash;
  } else if (pipeline.pixel.hash) {
    out.pixel_hash = pipeline.pixel.hash;
    out.pixel_modification = pipeline.pixel.modification;
  }
  StoredPipelineState& to = out.state;
  uint32_t number = 0;
  for (uint32_t i = 0; i < 4; ++i) {
    if (!ToFile(kFormats, pipeline.formats[i], number)) return false;
    to.color_formats[i] = uint16_t(number);
  }
  if (!ToFile(kFormats, pipeline.formats[4], number)) return false;
  to.depth_format = uint16_t(number);
  to.color_count = state.color_targets;
  to.samples = uint8_t(pipeline.samples);
  if (!ToFile(kTopologies, pipeline.topology, number)) return false;
  to.topology = uint8_t(number);
  to.cull_mode = uint8_t(state.cull_mode + 1);
  to.front_counter_clockwise = state.front_face ? 0 : 1;
  to.wireframe = state.polygon_mode ? 1 : 0;
  to.depth_clip = state.depth_clamp ? 0 : 1;
  to.depth_enable = state.depth_test;
  to.depth_write = state.depth_write;
  to.depth_compare = uint8_t(state.depth_compare + 1);
  if (state.stencil_test) {
    to.stencil_enable = 1;
    Face(state.front, to.stencil_front);
    Face(state.back, to.stencil_back);
    to.stencil_read_mask = state.stencil_compare_mask;
    to.stencil_write_mask = state.stencil_write_mask;
  }
  to.depth_bias = state.depth_bias_constant;
  to.depth_bias_slope = state.depth_bias_slope;
  for (uint32_t i = 0; i < state.color_targets && i < 4; ++i) {
    if (!Blend(state.targets[i], to.targets[i])) return false;
  }
  return true;
}

void ForRun(DrawPipeline& p, const RunFacts& run) {
  p.vertex.modification = StoredVertexModification(p.vertex.modification, run.clip_distances);
  if (p.pixel.hash) p.pixel.modification = StoredPixelModification(p.pixel.modification, run.texel_centre);
  if (!run.depth_unorm24 && p.formats[4] == kD24) p.formats[4] = kD32;
  if (run.bias_dynamic) {
    p.state.depth_bias_constant = p.state.depth_bias_constant || p.state.depth_bias_slope != 0.0f;
    p.state.depth_bias_slope = 0.0f;
  }
}

RunPipelines PipelinesFor(const std::vector<StoredPipeline>& stored, const RunFacts& run) {
  RunPipelines out;
  std::unordered_set<std::string> seen;
  for (const StoredPipeline& record : stored) {
    DrawPipeline p;
    const Stored what = FromStored(record, p);
    if (what == Stored::kUnknown) {
      ++out.unknown;
      continue;
    }
    ForRun(p, run);
    // D260 and D265: a surface that has no twin is drawn with one sample whatever the setting is.
    const bool other = p.samples > 1 && p.samples != run.samples;
    std::string key(1, char(what == Stored::kMotion));
    auto add = [&key](const void* bytes, size_t size) { key.append(static_cast<const char*>(bytes), size); };
    add(&p.vertex.hash, 8), add(&p.vertex.modification, 8), add(&p.pixel.hash, 8), add(&p.pixel.modification, 8);
    add(&p.state, sizeof(p.state)), add(p.formats, sizeof(p.formats)), add(&p.topology, 4), add(&p.samples, 4);
    if (!seen.insert(std::move(key)).second) {
      ++out.same;
      continue;
    }
    if (what == Stored::kMotion) {
      if (!other) out.motion.push_back(p);
    } else {
      (other ? out.other_msaa : out.now).push_back(p);
    }
  }
  return out;
}

}  // namespace bf_shaders
