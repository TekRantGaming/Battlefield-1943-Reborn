// Our conversion of the stored pipelines (stored_pipeline.h) against DiligentCore's own (its VulkanTypeConversions.cpp,
// Apache 2.0, compiled into this test alone): each value that NativeXRenderer 0.4.8.12 hands to Vulkan for a record
// must be the one our renderer hands to Vulkan for it. The descriptions are filled as NativeXRenderer's pipelines.cpp
// fills them. And each record goes there and back unchanged.
//
//   compare_stored_pipeline <random states> [<storage> ...]
//
// The records: all of the storages, and states drawn at random over every number a draw can have. Exit 0 when all are
// equal. Built by reference.py pipelines with the compiler of the reference. Named .cc since the repo's own compile
// check has no DiligentCore.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "pch.h"
#include "VulkanTypeConversions.hpp"

#include "../storage_reader.h"
#include "../stored_pipeline.h"

// What other functions of DiligentCore's file need to link. Nothing here calls them.
namespace Diligent {
DebugMessageCallbackType DebugMessageCallback = nullptr;
const TextureFormatAttribs& GetTextureFormatAttribs(TEXTURE_FORMAT) { std::abort(); }
}  // namespace Diligent

using namespace bf_shaders;
namespace dg = Diligent;

static uint64_t compared = 0, wrong = 0, refused = 0;

static void expect(uint64_t ours, uint64_t theirs, const char* field, const StoredPipeline& record) {
  ++compared;
  if (ours == theirs) return;
  if (++wrong <= 20) {
    std::printf("%s: ours %llu, DiligentCore %llu (vertex shader %016llX)\n", field, (unsigned long long)ours,
                (unsigned long long)theirs, (unsigned long long)record.vertex_hash);
  }
}

static dg::StencilOpDesc face(const uint8_t (&ops)[4]) {
  dg::StencilOpDesc desc;
  desc.StencilFailOp = dg::STENCIL_OP(ops[0]);
  desc.StencilDepthFailOp = dg::STENCIL_OP(ops[1]);
  desc.StencilPassOp = dg::STENCIL_OP(ops[2]);
  desc.StencilFunc = dg::COMPARISON_FUNCTION(ops[3]);
  return desc;
}

static void compare_face(const bf::render::draw::StencilFace& ours, const VkStencilOpState& theirs,
                         const bf::render::draw::FixedState& state, const StoredPipeline& record) {
  expect(ours.fail, theirs.failOp, "stencil fail", record);
  expect(ours.pass, theirs.passOp, "stencil pass", record);
  expect(ours.depth_fail, theirs.depthFailOp, "stencil depth fail", record);
  expect(ours.compare, theirs.compareOp, "stencil compare", record);
  if (state.stencil_test) {
    expect(state.stencil_compare_mask, theirs.compareMask, "stencil compare mask", record);
    expect(state.stencil_write_mask, theirs.writeMask, "stencil write mask", record);
  }
}

static void compare(const StoredPipeline& record, bool must_convert) {
  DrawPipeline p;
  const Stored what = FromStored(record, p);
  if (what == Stored::kUnknown) {
    ++refused;
    if (must_convert) expect(0, 1, "a state every draw can have was refused", record);
    return;
  }
  StoredPipeline back;
  const bool named = ToStored(p, back, what == Stored::kMotion);
  expect(named && !std::memcmp(&back, &record, sizeof(back)), 1, "the record there and back", record);

  const StoredPipelineState& s = record.state;
  const bf::render::draw::FixedState& state = p.state;
  for (int i = 0; i < 4; ++i) {
    expect(p.formats[i], dg::TexFormatToVkFormat(dg::TEXTURE_FORMAT(s.color_formats[i])), "color format", record);
  }
  expect(p.formats[4], dg::TexFormatToVkFormat(dg::TEXTURE_FORMAT(s.depth_format)), "depth format", record);
  VkPrimitiveTopology topology;
  uint32_t patches = 0;
  dg::PrimitiveTopology_To_VkPrimitiveTopologyAndPatchCPCount(dg::PRIMITIVE_TOPOLOGY(s.topology), topology, patches);
  expect(p.topology, topology, "topology", record);
  expect(p.samples, s.samples, "samples", record);

  dg::RasterizerStateDesc r;
  r.FillMode = s.wireframe ? dg::FILL_MODE_WIREFRAME : dg::FILL_MODE_SOLID;
  r.CullMode = dg::CULL_MODE(s.cull_mode);
  r.FrontCounterClockwise = s.front_counter_clockwise != 0;
  r.DepthClipEnable = s.depth_clip != 0;
  r.ScissorEnable = dg::True;
  r.DepthBias = s.depth_bias;
  r.SlopeScaledDepthBias = s.depth_bias_slope;
  const VkPipelineRasterizationStateCreateInfo raster = dg::RasterizerStateDesc_To_VkRasterizationStateCI(r);
  expect(state.depth_clamp, raster.depthClampEnable, "depth clamp", record);
  expect(state.polygon_mode, raster.polygonMode, "polygon mode", record);
  expect(state.cull_mode, raster.cullMode, "cull mode", record);
  expect(state.front_face, raster.frontFace, "front face", record);
  expect(state.depth_bias_constant || state.depth_bias_slope != 0.0f, raster.depthBiasEnable, "depth bias on", record);
  expect(float(state.depth_bias_constant) == raster.depthBiasConstantFactor, 1, "depth bias", record);
  expect(state.depth_bias_slope == raster.depthBiasSlopeFactor, 1, "depth bias slope", record);

  dg::DepthStencilStateDesc d;
  d.DepthEnable = s.depth_enable != 0;
  d.DepthWriteEnable = s.depth_write != 0;
  d.DepthFunc = dg::COMPARISON_FUNCTION(s.depth_compare);
  d.StencilEnable = s.stencil_enable != 0;
  d.StencilReadMask = s.stencil_read_mask;
  d.StencilWriteMask = s.stencil_write_mask;
  if (s.stencil_enable) d.FrontFace = face(s.stencil_front), d.BackFace = face(s.stencil_back);
  const VkPipelineDepthStencilStateCreateInfo depth = dg::DepthStencilStateDesc_To_VkDepthStencilStateCI(d);
  expect(state.depth_test, depth.depthTestEnable, "depth test", record);
  expect(state.depth_write, depth.depthWriteEnable, "depth write", record);
  expect(state.depth_compare, depth.depthCompareOp, "depth compare", record);
  expect(state.stencil_test, depth.stencilTestEnable, "stencil test", record);
  compare_face(state.front, depth.front, state, record);
  compare_face(state.back, depth.back, state, record);

  dg::BlendStateDesc b;
  b.IndependentBlendEnable = dg::True;
  for (uint32_t i = 0; i < 4; ++i) {
    const StoredPipelineState::Target& t = s.targets[i];
    dg::RenderTargetBlendDesc& target = b.RenderTargets[i];
    target.BlendEnable = t.blend_enable != 0;
    if (t.blend_enable) {
      target.SrcBlend = dg::BLEND_FACTOR(t.src);
      target.DestBlend = dg::BLEND_FACTOR(t.dst);
      target.BlendOp = dg::BLEND_OPERATION(t.op);
      target.SrcBlendAlpha = dg::BLEND_FACTOR(t.src_alpha);
      target.DestBlendAlpha = dg::BLEND_FACTOR(t.dst_alpha);
      target.BlendOpAlpha = dg::BLEND_OPERATION(t.op_alpha);
    }
    target.RenderTargetWriteMask = dg::COLOR_MASK(t.write_mask);
  }
  VkPipelineColorBlendStateCreateInfo blend = {};
  blend.attachmentCount = s.color_count;
  std::vector<VkPipelineColorBlendAttachmentState> attachments(4);
  dg::BlendStateDesc_To_VkBlendStateCI(b, blend, attachments);
  expect(state.color_targets, blend.attachmentCount, "color targets", record);
  for (uint32_t i = 0; i < s.color_count; ++i) {
    const bf::render::draw::BlendTarget& ours = state.targets[i];
    const VkPipelineColorBlendAttachmentState& theirs = attachments[i];
    expect(ours.enable, theirs.blendEnable, "blend", record);
    expect(ours.src, theirs.srcColorBlendFactor, "blend source", record);
    expect(ours.dst, theirs.dstColorBlendFactor, "blend destination", record);
    expect(ours.op, theirs.colorBlendOp, "blend operation", record);
    expect(ours.src_alpha, theirs.srcAlphaBlendFactor, "blend source alpha", record);
    expect(ours.dst_alpha, theirs.dstAlphaBlendFactor, "blend destination alpha", record);
    expect(ours.op_alpha, theirs.alphaBlendOp, "blend operation alpha", record);
    expect(ours.write_mask, theirs.colorWriteMask, "write mask", record);
  }
}

// A record as DrawPath::DrawInternal fills it, with every number it can put there.
static StoredPipeline at_random(std::mt19937_64& rng) {
  const auto pick = [&rng](uint32_t from, uint32_t to) { return uint8_t(from + rng() % (to - from + 1)); };
  StoredPipeline p;
  std::memset(&p, 0, sizeof(p));
  p.vertex_hash = rng() | 1;
  p.vertex_modification = rng();
  if (rng() % 8) p.pixel_hash = rng() | 1, p.pixel_modification = rng();
  StoredPipelineState& s = p.state;
  constexpr uint16_t kColors[] = {10, 16, 28, 34, 41};
  const bool depth = rng() % 8 != 0;
  s.color_count = pick(depth ? 0 : 1, 4);
  for (uint32_t i = 0; i < s.color_count; ++i) {
    if (i + 1 != s.color_count && rng() % 4 == 0) continue;  // a slot the draw does not write
    s.color_formats[i] = kColors[rng() % 5];
    StoredPipelineState::Target& t = s.targets[i];
    t.write_mask = pick(1, 15);
    if (rng() % 2) continue;
    t.blend_enable = 1;
    t.src = pick(1, 13), t.dst = pick(1, 13), t.op = pick(1, 5);
    t.src_alpha = pick(1, 13), t.dst_alpha = pick(1, 13), t.op_alpha = pick(1, 5);
  }
  s.depth_format = depth ? (rng() % 2 ? 45 : 20) : 0;
  s.samples = uint8_t(1u << rng() % 3);
  s.topology = pick(1, 5);
  s.cull_mode = pick(1, 3);
  s.front_counter_clockwise = pick(0, 1), s.wireframe = pick(0, 1), s.depth_clip = pick(0, 1);
  s.depth_compare = 8;
  if (depth) {
    s.depth_enable = pick(0, 1), s.depth_write = pick(0, 1), s.depth_compare = pick(1, 8);
    if (rng() % 2) {
      s.stencil_enable = 1;
      s.stencil_read_mask = uint8_t(rng()), s.stencil_write_mask = uint8_t(rng());
      for (uint8_t(*face)[4] : {&s.stencil_front, &s.stencil_back}) {
        for (int i = 0; i < 4; ++i) (*face)[i] = pick(1, 8);
      }
    }
    if (rng() % 2) s.depth_bias = int32_t(rng() % 20001) - 10000, s.depth_bias_slope = float(int(rng() % 2001) - 1000) / 64;
  }
  return p;
}

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "compare_stored_pipeline <random states> [<storage> ...]\n");
    return 2;
  }
  std::mt19937_64 rng(7);
  const uint64_t random = std::strtoull(argv[1], nullptr, 10);
  for (uint64_t i = 0; i < random; ++i) compare(at_random(rng), true);
  std::printf("%llu states at random: %llu values compared, %llu differ, %llu refused\n", (unsigned long long)random,
              (unsigned long long)compared, (unsigned long long)wrong, (unsigned long long)refused);
  uint64_t all_wrong = wrong;
  for (int i = 2; i < argc; ++i) {
    StorageContents contents;
    std::string error;
    if (!ReadStorage(argv[i], contents, &error)) {
      std::fprintf(stderr, "%s\n", error.c_str());
      return 1;
    }
    compared = wrong = refused = 0;
    for (const StoredPipeline& record : contents.pipelines) compare(record, false);
    std::printf("%s: %zu records, %llu values compared, %llu differ, %llu of no draw of this version\n", argv[i],
                contents.pipelines.size(), (unsigned long long)compared, (unsigned long long)wrong,
                (unsigned long long)refused);
    all_wrong += wrong;
  }
  return all_wrong ? 1 : 0;
}
