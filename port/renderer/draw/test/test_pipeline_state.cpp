// The differential test of the fixed function state (task T-0041): our pipeline_state.cpp against the reference
// built from the SDK (sdk_pipeline_state.cpp), on random registers biased to the cases that matter.
// Usage: test_pipeline_state --seed N --rounds N
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "../src/pipeline_state.h"
#include "reference_pipeline.h"

using namespace bf::render::draw;

namespace {

std::mt19937 g_random;
uint64_t g_failures = 0, g_checks = 0, g_draws = 0, g_stencil = 0, g_blend = 0, g_bias = 0, g_wire = 0, g_viewports = 0;

uint32_t next() { return uint32_t(g_random()); }
uint32_t below(uint32_t n) { return next() % n; }
bool chance(uint32_t percent) { return below(100) < percent; }

uint32_t float_bits(float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  return v;
}

// A float register: zero of either sign, NaN, infinities, huge, small, ordinary values, or random bits.
uint32_t random_float() {
  static const float kSpecial[] = {0.0f, -0.0f, 1.0f, -1.0f, 0.5f, 1e-7f, -1e-7f, 3e-8f, 1e-3f, -2.5f, 16.0f,
                                   1e9f, -1e9f, 3e38f, INFINITY, -INFINITY, NAN, -NAN, 1.0f / 16777215.0f};
  switch (below(4)) {
    case 0: return float_bits(kSpecial[below(sizeof(kSpecial) / sizeof(kSpecial[0]))]);
    case 1: return float_bits((float(next()) / 4294967296.0f - 0.5f) * 0.01f);
    case 2: return float_bits((float(next()) / 4294967296.0f - 0.5f) * 64.0f);
    default: return next();
  }
}

// A blend control: often replace (ONE, ZERO, ADD on both halves), often a usual blend, else random.
uint32_t random_blend() {
  switch (below(4)) {
    case 0: return 0x00010001u;
    case 1: return 0x07060706u;  // src alpha, inverse src alpha, add
    case 2: return (below(17)) | (below(8) << 5) | (below(17) << 8) | (below(17) << 16) | (below(8) << 21) |
                   (below(17) << 24);
    default: return next();
  }
}

void check(const char* what, uint64_t got, uint64_t want, uint32_t round) {
  ++g_checks;
  if (got == want) return;
  if (++g_failures <= 30)
    std::printf("FAIL round %u %s: ours %llX reference %llX\n", round, what, (unsigned long long)got,
                (unsigned long long)want);
}

}  // namespace

int main(int argc, char** argv) {
  uint32_t seed = 1, rounds = 100000;
  for (int i = 1; i + 1 < argc; i += 2) {
    if (!std::strcmp(argv[i], "--seed")) seed = uint32_t(std::atoi(argv[i + 1]));
    if (!std::strcmp(argv[i], "--rounds")) rounds = uint32_t(std::atoi(argv[i + 1]));
  }
  g_random.seed(seed);

  for (uint32_t round = 0; round < rounds; ++round) {
    FixedRegisters r;
    r.surface_info = chance(10) ? (next() & ~0x3FFFu) : (chance(80) ? (1280 | (below(3) << 16)) : next());
    for (uint32_t i = 0; i < 4; ++i) r.color_info[i] = chance(70) ? (below(16) << 16) | below(2048) : next();
    r.depth_info = next();
    r.screen_scissor[0] = chance(70) ? 0 : next();
    r.screen_scissor[1] = chance(70) ? (8192u << 16) | 8192u : next();
    r.window_offset = chance(50) ? 0 : next();
    r.window_scissor[0] = chance(50) ? (below(64) | (below(64) << 16) | (chance(50) ? 0x80000000u : 0)) : next();
    r.window_scissor[1] = chance(50) ? (below(1400) | (below(800) << 16)) : next();
    r.color_mask = chance(40) ? 0xFFFF : next() & 0xFFFF;
    r.stencil_back = next();
    r.stencil = next();
    for (uint32_t i = 0; i < 6; ++i) r.viewport[i] = chance(70) ? float_bits(float(below(2000)) - 500.0f) : random_float();
    r.vte_control = chance(60) ? 0x3F | (next() & ~0x3Fu) : next();
    r.vertex_control = next();
    r.program_control = chance(15) ? (7u << 24) | (next() & 0xF8FFFFFF) : next();
    r.draw_initiator = chance(80) ? below(0x17) | (next() & ~0x3Fu) : next();
    r.depth_control = next();
    if (chance(15)) r.depth_control = (r.depth_control & ~0x76u) | 0x72u;  // z on, no write, always
    if (chance(20)) r.depth_control &= ~1u;
    for (uint32_t i = 0; i < 4; ++i) r.blend_control[i] = random_blend();
    r.color_control = next();
    r.clip_control = next();
    r.mode_control = next();
    if (chance(40)) r.mode_control &= ~3u;  // nothing culled
    r.edram_mode = chance(85) ? (chance(70) ? 4u : 5u) | (next() & ~7u) : next();
    r.output_path = chance(70) ? 0 : next();
    for (uint32_t i = 0; i < 4; ++i) r.polygon_offset[i] = chance(50) ? 0 : random_float();

    const bool pixel_shader = chance(85);
    const uint32_t pixel_writes = chance(50) ? 1 : below(16);
    const uint32_t bound = chance(50) ? 0x1F : below(32);
    const float scale = chance(50) ? 1.0f : (chance(50) ? 2.0f : float(1 + below(400)) / 100.0f);
    DrawCaps caps;
    caps.wireframe = chance(80);
    caps.depth_clamp = chance(80);
    caps.alpha_to_coverage_blend_msaa = chance(70);
    caps.alpha_to_coverage_blend_one = chance(30);

    // The same registers for the reference.
    const std::vector<ref::RegisterWrite> writes = {
        {0x2000, r.surface_info},      {0x2001, r.color_info[0]},     {0x2002, r.depth_info},
        {0x2003, r.color_info[1]},     {0x2004, r.color_info[2]},     {0x2005, r.color_info[3]},
        {0x200E, r.screen_scissor[0]}, {0x200F, r.screen_scissor[1]}, {0x2080, r.window_offset},
        {0x2081, r.window_scissor[0]}, {0x2082, r.window_scissor[1]}, {0x2104, r.color_mask},
        {0x210C, r.stencil_back},      {0x210D, r.stencil},           {0x2180, r.program_control},
        {0x210F, r.viewport[0]},       {0x2110, r.viewport[1]},       {0x2111, r.viewport[2]},
        {0x2112, r.viewport[3]},       {0x2113, r.viewport[4]},       {0x2114, r.viewport[5]},
        {0x2206, r.vte_control},       {0x2302, r.vertex_control},
        {0x21FC, r.draw_initiator},    {0x2200, r.depth_control},     {0x2201, r.blend_control[0]},
        {0x2202, r.color_control},     {0x2204, r.clip_control},      {0x2205, r.mode_control},
        {0x2208, r.edram_mode},        {0x2209, r.blend_control[1]},  {0x220A, r.blend_control[2]},
        {0x220B, r.blend_control[3]},  {0x2284, r.output_path},       {0x2380, r.polygon_offset[0]},
        {0x2381, r.polygon_offset[1]}, {0x2382, r.polygon_offset[2]}, {0x2383, r.polygon_offset[3]},
    };
    // The viewport: NativeXRenderer's arguments half of the time, else others the SDK allows.
    ViewportOptions options;
    if (chance(50)) {
      options.scale_x = 1 + below(3), options.scale_y = 1 + below(3);
      options.origin_bottom_left = chance(50);
      options.x_max = chance(50) ? 16384 : 1 + below(16384);
      options.y_max = chance(50) ? 16384 : 1 + below(16384);
      options.x_max = options.x_max < options.scale_x ? options.scale_x : options.x_max;
      options.y_max = options.y_max < options.scale_y ? options.scale_y : options.y_max;
      options.allow_reverse_z = chance(50);
      options.full_float24_in_0_to_1 = chance(50);
    }
    const bool writes_depth = chance(20);
    ref::PipelineResult want;
    ref::pipeline(writes, pixel_shader, pixel_writes, bound, scale,
                  {caps.wireframe, caps.depth_clamp, caps.alpha_to_coverage_blend_msaa,
                   caps.alpha_to_coverage_blend_one},
                  {options.scale_x, options.scale_y, options.origin_bottom_left, options.x_max, options.y_max,
                   options.allow_reverse_z, options.full_float24_in_0_to_1, writes_depth},
                  want);

    const Rasterization raster = rasterization(r, pixel_shader, pixel_writes);
    check("polygonal", raster.polygonal, want.polygonal, round);
    check("rasterizes", raster.rasterizes, want.rasterizes, round);
    check("depth control", raster.depth_control, want.depth_control, round);
    check("color mask", raster.color_mask, want.color_mask, round);
    const Scissor s = scissor(r);
    check("scissor x", s.offset[0], want.scissor[0], round);
    check("scissor y", s.offset[1], want.scissor[1], round);
    check("scissor width", s.extent[0], want.scissor[2], round);
    check("scissor height", s.extent[1], want.scissor[3], round);
    const Viewport v = viewport(r, raster.depth_control, writes_depth, options);
    for (uint32_t i = 0; i < 2; ++i) {
      check("viewport offset", v.xy_offset[i], want.viewport_offset[i], round);
      check("viewport extent", v.xy_extent[i], want.viewport_extent[i], round);
    }
    check("z min", float_bits(v.z_min), float_bits(want.z_min), round);
    check("z max", float_bits(v.z_max), float_bits(want.z_max), round);
    for (uint32_t i = 0; i < 3; ++i) {
      check("ndc scale", float_bits(v.ndc_scale[i]), float_bits(want.ndc_scale[i]), round);
      check("ndc offset", float_bits(v.ndc_offset[i]), float_bits(want.ndc_offset[i]), round);
    }
    g_viewports += v.xy_extent[0] && v.xy_extent[1];

    FixedDraw got;
    const bool draws = fixed_state(r, raster, bound, scale, caps, got);
    check("draws", draws, want.draws, round);
    check("final color mask", got.color_mask, want.final_color_mask, round);
    if (!draws || !want.draws) continue;
    ++g_draws;
    const FixedState& f = got.state;
    g_stencil += f.stencil_test;
    g_wire += f.polygon_mode != 0;
    g_bias += f.depth_bias_constant != 0;
    check("attachments", f.color_targets, want.attachments, round);
    check("depth target", f.depth_target, want.depth_target, round);
    check("cull", f.cull_mode, want.cull_mode, round);
    check("front face", f.front_face, want.front_face, round);
    check("polygon mode", f.polygon_mode, want.polygon_mode, round);
    check("depth clamp", f.depth_clamp, want.depth_clamp, round);
    check("depth test", f.depth_test, want.depth_test, round);
    check("depth write", f.depth_write, want.depth_write, round);
    check("depth compare", f.depth_compare, want.depth_compare, round);
    check("stencil test", f.stencil_test, want.stencil_test, round);
    const uint8_t front[4] = {f.front.fail, f.front.pass, f.front.depth_fail, f.front.compare};
    const uint8_t back[4] = {f.back.fail, f.back.pass, f.back.depth_fail, f.back.compare};
    for (uint32_t i = 0; i < 4; ++i) {
      check("stencil front", front[i], want.front[i], round);
      check("stencil back", back[i], want.back[i], round);
    }
    check("compare mask", f.stencil_compare_mask, want.compare_mask, round);
    check("write mask", f.stencil_write_mask, want.write_mask, round);
    check("reference", got.stencil_reference, want.reference, round);
    check("bias constant", float_bits(float(f.depth_bias_constant)), float_bits(want.depth_bias_constant), round);
    check("bias slope", float_bits(f.depth_bias_slope), float_bits(want.depth_bias_slope), round);
    check("bias enable", f.depth_bias_constant != 0 || f.depth_bias_slope != 0.0f, want.depth_bias_enable, round);
    for (uint32_t i = 0; i < f.color_targets; ++i) {
      const BlendTarget& t = f.targets[i];
      const ref::PipelineResult::Target& w = want.targets[i];
      g_blend += t.enable;
      check("blend enable", t.enable, w.enable, round);
      check("blend src", t.src, w.src, round);
      check("blend dst", t.dst, w.dst, round);
      check("blend op", t.op, w.op, round);
      check("blend src alpha", t.src_alpha, w.src_alpha, round);
      check("blend dst alpha", t.dst_alpha, w.dst_alpha, round);
      check("blend op alpha", t.op_alpha, w.op_alpha, round);
      check("write mask", t.write_mask, w.write_mask, round);
    }
  }

  // The integer polygon offset alone, over many more floats.
  for (uint32_t round = 0; round < rounds * 4; ++round) {
    const uint32_t bits = random_float();
    float value;
    std::memcpy(&value, &bits, 4);
    const uint32_t format = below(2);
    check("integer offset", uint32_t(integer_polygon_offset(format, value)), uint32_t(ref::integer_offset(format, value)),
          round);
  }

  std::printf("pipeline state seed %u: %llu checks, %llu draws (%llu stencil, %llu blended targets, %llu biased, "
              "%llu wireframe), %llu viewports not empty, %llu failures\n",
              seed, (unsigned long long)g_checks, (unsigned long long)g_draws, (unsigned long long)g_stencil,
              (unsigned long long)g_blend, (unsigned long long)g_bias, (unsigned long long)g_wire,
              (unsigned long long)g_viewports, (unsigned long long)g_failures);
  return g_failures ? 1 : 0;
}
